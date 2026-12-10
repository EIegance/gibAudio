"""Builds the gibAudio app icon from the owner's drawn "gib" letters (assets/logo/gib.svg).

The letter paths are used exactly as drawn; this script only places them on a tile, recolors
them, and rasterizes. Run:  python scripts/make_icon.py          (final files)
                            python scripts/make_icon.py --sheet  (also docs/logo/icon/sheet.png)
Writes: src/ui/res/gibaudio.ico (the pick, FINAL), installer/wizard-small.png, assets/logo/icon.svg,
        assets/logo/icon-256.png, and every concept as src/ui/res/icons/concept-N.ico with
        src/ui/res/icons/concepts.txt (N|name|description).   Needs: resvg_py, Pillow.
"""
import io
import os
import re
import struct
import sys

import resvg_py
from PIL import Image, ImageDraw, ImageFont

ROOT = os.path.normpath(os.path.join(os.path.dirname(os.path.abspath(__file__)), '..'))
SRC = os.path.join(ROOT, 'assets', 'logo', 'gib.svg')

AMBER = '#ffb040'     # Vintage Rack accent
CHARCOAL = '#242426'  # tile, between the theme's frame and panel greys
EDGE = '#3c3c40'      # hairline that keeps the tile visible on a dark taskbar
INK = '#14100a'       # theme "onAccent"
CREAM = '#e8e3d5'     # Matte Cream body
CREAM_EDGE = '#bdb7a6'
# Subtle brushed metal for the light letters (concept 6): a soft vertical sheen, light at the
# top, a faint darker horizon just below the middle, a little lift at the foot.
METAL = [(0.00, '#fbfaf6'), (0.46, '#e7e4dc'), (0.54, '#d2cec4'), (1.00, '#e3e0d8')]

ICO_SIZES = [16, 20, 24, 32, 40, 48, 64, 128, 256]
FINAL = '5'   # the owner's pick

# In sheet order; the number is also the file name src/ui/res/icons/concept-N.ico
CONCEPTS = {
    '1': dict(name='Amber on graphite', desc='amber gib on a dark rounded tile',
              tile=CHARCOAL, edge=EDGE, glyph=AMBER),
    '2': dict(name='Ink on amber', desc='near-black gib on a solid amber tile',
              tile=AMBER, edge=None, glyph=INK),
    '3': dict(name='Amber, no tile', desc='amber gib on its own with a thin dark edge, no tile',
              tile=None, edge=None, glyph=AMBER, outline=INK),
    '4': dict(name='Cream, amber dot', desc='cream gib on a dark rounded tile, only the i-dot in amber',
              tile=CHARCOAL, edge=EDGE, glyph=CREAM, dot=AMBER),
    '5': dict(name='Ink on cream', desc='near-black gib on a warm cream tile',
              tile=CREAM, edge=CREAM_EDGE, glyph=INK),
    '6': dict(name='Silver on graphite', desc='brushed-silver gib (subtle metal sheen) on a dark rounded tile',
              tile=CHARCOAL, edge=EDGE, glyph='metal'),
}
for _n, _c in CONCEPTS.items():
    _c['label'] = '%s  %s' % (_n, _c['name'])


def load_glyph():
    s = open(SRC, encoding='utf-8').read()
    vb = [float(v) for v in re.search(r'viewBox="([^"]+)"', s).group(1).split()]
    paths = re.findall(r'<path[^>]*\sd="([^"]+)"', s)
    assert len(paths) == 3, 'expected g, i, b'
    g, i, b = paths
    cut = i.index('Z') + 1          # the i is dot + stem; split so the dot can take its own color
    return vb[2], vb[3], g, i[cut:], i[:cut], b


GW, GH, G, STEM, DOT, B = load_glyph()
# Drawn gaps between the letters, in glyph units (g|i and i|b). Read off the paths:
# g ends at x=41.37, the i spans 44.68..52.54, the b starts at 55.10.
GAP_GI, GAP_IB = 44.68 - 41.37, 55.10 - 52.54


def render(svg, size):
    return Image.open(io.BytesIO(bytes(resvg_py.svg_to_bytes(svg_string=svg, width=size, height=size)))).convert('RGBA')


def _centroid():
    svg = ('<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 %g %g"><path d="%s" fill="#fff"/></svg>'
           % (GW, GW, ' '.join((G, STEM, DOT, B))))
    a = render(svg, 400).getchannel('A')
    w, h = a.size
    px = a.load()
    sx = sy = n = 0
    for y in range(0, h, 2):
        for x in range(0, w, 2):
            v = px[x, y]
            sx += x * v; sy += y * v; n += v
    return sx / n * GW / w, sy / n * GW / h


CX, CY = _centroid()
# optical center: halfway between the box center and the ink's center of mass
OX, OY = (GW / 2 + CX) / 2, (GH / 2 + CY) / 2


def layout(name, size):
    """Per-size tuning, in 256-canvas units (weight: glyph units). Small sizes get the tile to the
    edge, bigger letters, a touch more weight, and the letters eased apart so they do not fuse."""
    c = dict(CONCEPTS[name])
    small = size <= 24
    mid = 24 < size <= 48
    c['weight'] = {16: 0.9, 20: 0.7, 24: 0.5}.get(size, 0.0)
    c['gap_px'] = 1.0 if size <= 48 else 0.0     # keep at least this much air between letters
    # Small sizes: center the letters' outline exactly (equal margins, edges on whole pixels).
    # The optical center and the sharpening nudges each move it by up to half a pixel, which
    # reads as off-center at 16-24 px.
    c['box_center'] = size <= 48
    if c['tile']:
        c['margin'] = 0 if small else (4 if mid else 10)
        c['radius'] = 0.215 * (256 - 2 * c['margin'])
        c['width'] = 0.88 if small else (0.78 if mid else 0.70)
        c['edge_w'] = 256.0 / size if size <= 64 else 3.0      # one device pixel when small
        if size <= 20:
            c['edge'] = None                                   # no room for a hairline
    else:
        c['margin'] = 0
        c['outline_px'] = 0.5 if size <= 48 else 0.0   # edge width: device pixels when small...
        c['outline_w'] = 0.0 if size <= 48 else 3.6     # ...glyph units when large
        c['width'] = 1.0 if small else 0.92
    return c


def icon_svg(name, size=256, nudge=(0.0, 0.0), probe=False):
    """probe=True: just the letters in white, same placement (used to find the sharpest position)."""
    c = layout(name, size)
    m = c['margin']
    t = 256 - 2 * m
    px = 256.0 / size                         # one device pixel in canvas units
    ow = c.get('outline_w', 0.0)
    k = c['width'] * t / GW
    # scale k (canvas units per glyph unit) and the extra letter spacing depend on each other
    e_gi = e_ib = 0.0
    for _ in range(8):
        if c.get('outline_px'):
            ow = c['outline_px'] * px / k
        k = c['width'] * t / (GW + e_gi + e_ib + 2 * ow)
        need = c['gap_px'] * px / k + c['weight']
        e_gi, e_ib = max(0.0, need - GAP_GI), max(0.0, need - GAP_IB)
    ox, oy = OX, OY
    if c['box_center']:
        # width in device pixels -> the nearest whole number with the tile's parity, so both
        # side margins are equal whole pixels
        w_units = GW + e_gi + e_ib + 2 * ow
        w_px = w_units * k / px
        n = round(w_px)
        if (size - n) % 2:
            n += 1 if w_px > n else -1
        k *= n / w_px
        ox, oy = GW / 2, GH / 2
    tx = 128 - (ox + (e_ib - e_gi) / 2) * k + nudge[0] * px
    ty = 128 - oy * k + nudge[1] * px
    out = ['<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 256 256">']
    if c['glyph'] == 'metal' and not probe:
        # in the letters' own units (inside the transform below), so one sheen spans all three
        out.append('<defs><linearGradient id="metal" gradientUnits="userSpaceOnUse" x1="0" y1="0" x2="0" y2="%g">%s'
                   '</linearGradient></defs>' % (GH, ''.join('<stop offset="%g" stop-color="%s"/>' % st for st in METAL)))
    if c['tile'] and not probe:
        rect = '<rect x="%g" y="%g" width="%g" height="%g" rx="%.2f" fill="%s"/>'
        if c['edge']:
            e = c['edge_w']
            out.append(rect % (m, m, t, t, c['radius'], c['edge']))
            out.append(rect % (m + e, m + e, t - 2 * e, t - 2 * e, c['radius'] - e, c['tile']))
        else:
            out.append(rect % (m, m, t, t, c['radius'], c['tile']))
    parts = [(G, -e_gi, 'glyph'), (STEM, 0.0, 'glyph'), (DOT, 0.0, 'dot'), (B, e_ib, 'glyph')]
    out.append('<g transform="translate(%.3f %.3f) scale(%.4f)">' % (tx, ty, k))
    move = lambda dx: ' transform="translate(%.3f 0)"' % dx if dx else ''
    if c.get('outline') and ow > 0 and not probe:
        for d, dx, _ in parts:
            out.append('<path d="%s"%s fill="none" stroke="%s" stroke-width="%.2f" stroke-linejoin="round"/>'
                       % (d, move(dx), c['outline'], 2 * ow + c['weight']))
    for d, dx, role in parts:
        col = '#ffffff' if probe else c.get(role, c['glyph'])
        if col == 'metal':
            col = 'url(#metal)'
        sw = ' stroke="%s" stroke-width="%.2f" stroke-linejoin="round"' % (col, c['weight']) if c['weight'] else ''
        out.append('<path d="%s"%s fill="%s"%s/>' % (d, move(dx), col, sw))
    out.append('</g>')
    out.append('</svg>')
    return '\n'.join(out)


_nudges = {}


def best_nudge(name, size):
    """For small sizes, slide the letters by a fraction of a pixel so the stems sit on the pixel grid."""
    if size > 48:
        return (0.0, 0.0)
    if (name, size) not in _nudges:
        best, arg = None, (0.0, 0.0)
        steps = [i / 8.0 for i in range(-4, 4)]
        if layout(name, size)['box_center']:   # stay exactly centered: no nudging
            xsteps, steps = [0.0], [0.0]
        else:
            xsteps = steps
        for dy in steps:
            for dx in xsteps:
                a = render(icon_svg(name, size, (dx, dy), probe=True), size).getchannel('A')
                # fewer half-covered pixels = sharper; ties go to the smallest move
                blur = sum(min(v, 255 - v) for v in a.tobytes())
                score = (blur, abs(dx) + abs(dy))
                if best is None or score < best:
                    best, arg = score, (dx, dy)
        _nudges[(name, size)] = arg
    return _nudges[(name, size)]


def icon_png(name, size):
    return render(icon_svg(name, size, best_nudge(name, size)), size)


def write_ico(path, images):
    """32-bit ICO: BMP entries below 256 (works with every loader and rc.exe), PNG for 256."""
    blobs = []
    for im in images:
        w, h = im.size
        if w >= 256:
            b = io.BytesIO(); im.save(b, 'PNG', optimize=True); blobs.append(b.getvalue()); continue
        bgra = im.tobytes('raw', 'BGRA')
        rows = [bgra[y * w * 4:(y + 1) * w * 4] for y in range(h)][::-1]
        mask_row = b'\x00' * (((w + 31) // 32) * 4)
        hdr = struct.pack('<IiiHHIIiiII', 40, w, h * 2, 1, 32, 0, w * h * 4, 0, 0, 0, 0)
        blobs.append(hdr + b''.join(rows) + mask_row * h)
    out = struct.pack('<HHH', 0, 1, len(images))
    off = 6 + 16 * len(images)
    for im, blob in zip(images, blobs):
        w, h = im.size
        out += struct.pack('<BBBBHHII', w % 256, h % 256, 0, 0, 1, 32, len(blob), off)
        off += len(blob)
    with open(path, 'wb') as f:
        f.write(out + b''.join(blobs))


def write_final(name=FINAL):
    p = lambda *a: os.path.join(ROOT, *a)
    write_ico(p('src', 'ui', 'res', 'gibaudio.ico'), [icon_png(name, s) for s in ICO_SIZES])
    old = p('installer', 'wizard-small.png')
    wiz = Image.open(old).size[0] if os.path.exists(old) else 55
    icon_png(name, wiz).save(old)
    icon_png(name, 256).save(p('assets', 'logo', 'icon-256.png'))
    # every concept as its own .ico, so a build can switch between them
    os.makedirs(p('src', 'ui', 'res', 'icons'), exist_ok=True)
    for n in CONCEPTS:
        write_ico(p('src', 'ui', 'res', 'icons', 'concept-%s.ico' % n), [icon_png(n, s) for s in ICO_SIZES])
        icon_png(n, 48).save(p('src', 'ui', 'res', 'icons', 'concept-%s.png' % n))   # the Settings picker's thumbnail
    with open(p('src', 'ui', 'res', 'icons', 'concepts.txt'), 'w', encoding='utf-8', newline='\n') as f:
        for n, c in CONCEPTS.items():
            f.write('%s|%s|%s\n' % (n, c['name'], c['desc']))
    with open(p('assets', 'logo', 'icon.svg'), 'w', encoding='utf-8', newline='\n') as f:
        f.write(icon_svg(name, 256) + '\n')
    print('wrote gibaudio.ico %s, wizard-small.png %dpx, icon.svg, icon-256.png (concept %s), icons/concept-1..%d.ico + concepts.txt'
          % (ICO_SIZES, wiz, name, len(CONCEPTS)))


def write_sheet():
    try:
        font = ImageFont.truetype('segoeui.ttf', 15); small = ImageFont.truetype('segoeui.ttf', 11)
    except OSError:
        font = small = ImageFont.load_default()
    sizes = [256, 48, 32, 24, 16]
    DARK, LIGHT = (0x20, 0x20, 0x20), (0xf3, 0xf3, 0xf3)
    names = list(CONCEPTS)
    half_w = 20 + 256 + 24 + 48 + 20 + 32 + 20 + 24 + 20 + 16 + 20 + 130
    row_h = 256 + 56
    bar_h = 48
    H = row_h * len(names) + 30 + 2 * (bar_h + 26)
    sheet = Image.new('RGB', (half_w * 2, H), DARK)
    d = ImageDraw.Draw(sheet)
    d.rectangle([half_w, 0, half_w * 2, H], fill=LIGHT)
    for r, n in enumerate(names):
        y0 = r * row_h + 34
        for side, (bg, fg) in enumerate(((DARK, (200, 200, 200)), (LIGHT, (60, 60, 60)))):
            x = side * half_w + 20
            d.text((x, y0 - 26), CONCEPTS[n]['label'] + ('   <- chosen' if n == FINAL else ''), fill=fg, font=font)
            for s in sizes:
                im = icon_png(n, s)
                sheet.paste(im, (x, y0 + 256 - s), im)
                if s != 256:
                    d.text((x, y0 + 256 + 4), str(s), fill=fg, font=small)
                x += s + (24 if s == 256 else 20)
            # 16 px and 24 px magnified so the pixels can be judged
            for s, z, yy in ((16, 6, y0), (24, 4, y0 + 120)):
                im = Image.new('RGBA', (s, s), bg + (255,)); ic = icon_png(n, s); im.alpha_composite(ic)
                sheet.paste(im.resize((s * z, s * z), Image.NEAREST), (x, yy))
                d.text((x, yy + s * z + 2), '%d px x%d' % (s, z), fill=fg, font=small)
    # mock taskbars: 24 px app icons, then a 16 px tray group
    y = row_h * len(names) + 30
    for bar, fg, title in (((0x1c, 0x1c, 0x1c), (170, 170, 170), 'dark taskbar'), ((0xe9, 0xee, 0xf3), (70, 70, 70), 'light taskbar')):
        d.rectangle([0, y, half_w * 2, y + bar_h + 26], fill=bar)
        d.text((20, y + 4), title + ' - 24 px pinned, 16 px tray (order ' + ' '.join(names) + ')', fill=fg, font=small)
        x = 300
        for n in names:
            im = icon_png(n, 24); sheet.paste(im, (x, y + 26 + 6), im)
            d.rectangle([x + 4, y + 26 + 36, x + 19, y + 26 + 38], fill=fg)
            x += 44
        x += 120
        for n in names:
            im = icon_png(n, 16); sheet.paste(im, (x, y + 26 + 10), im); x += 28
        x += 120
        for n in names:  # 150% scaling: 36 px pinned, 24 px tray
            im = icon_png(n, 40).resize((36, 36), Image.LANCZOS); sheet.paste(im, (x, y + 26), im); x += 56
        y += bar_h + 26
    out = os.path.join(ROOT, 'docs', 'logo', 'icon')
    os.makedirs(out, exist_ok=True)
    sheet.save(os.path.join(out, 'sheet.png'))
    print('wrote docs/logo/icon/sheet.png')


if __name__ == '__main__':
    if '--sheet' in sys.argv:
        write_sheet()
    write_final()
