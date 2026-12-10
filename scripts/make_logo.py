"""Writes the gibAudio logo (scanline waveform) to docs/logo/final/.

Mirrors src/ui/Logo.h: keep the numbers in sync. Run:  python scripts/make_logo.py
Outputs: mark.svg (free-standing), icon.svg (on the app tile), logo.svg / logo-light.svg
(mark + wordmark), icon-<size>.png, mark-512.png, preview.png. PNGs need Pillow.
"""
import os

HEIGHTS = [0.16, 0.34, 0.56, 0.82, 1.00, 0.70, 0.90, 0.62, 0.40, 0.24, 0.12]
SMALL_PICK = [1, 3, 4, 6, 8]
TEAL, ICE = (40, 200, 190), (190, 250, 245)
TILE_TOP, TILE_BOT = (22, 40, 46), (11, 22, 27)
OUT = os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', 'docs', 'logo', 'final')


def lines(tiny):
    hs = [HEIGHTS[i] for i in SMALL_PICK] if tiny else HEIGHTS
    n = len(hs)
    hw = 0.055 if tiny else 0.024
    return [(0.10 + 0.80 * (i + 0.5) / n, 0.5 * 0.92 * h) for i, h in enumerate(hs)], hw


def hexc(c):
    return '#%02x%02x%02x' % c


def mark_svg_body(x0, y0, size, tiny=False, top=ICE, bot=TEAL, scan_op=0.47):
    ls, hw = lines(tiny)
    out = []
    cy = y0 + size / 2
    th = max(1.0, size * 0.03)
    for xa, xb in ((0, 0.07), (0.93, 1.0)):
        out.append(f'<rect x="{x0 + xa * size:.2f}" y="{cy - th / 2:.2f}" width="{(xb - xa) * size:.2f}" height="{th:.2f}" '
                   f'fill="{hexc(bot)}" fill-opacity="{scan_op}"/>')
    w = hw * 2 * size
    for cx, hh in ls:
        x = x0 + cx * size - w / 2
        out.append(f'<rect x="{x:.2f}" y="{cy - hh * size:.2f}" width="{w:.2f}" height="{2 * hh * size:.2f}" rx="{w / 2:.2f}" '
                   f'fill="url(#g)"/>')
    grad = (f'<linearGradient id="g" gradientUnits="userSpaceOnUse" x1="0" y1="{cy - 0.46 * size:.2f}" x2="0" '
            f'y2="{cy + 0.46 * size:.2f}"><stop offset="0" stop-color="{hexc(top)}"/><stop offset="1" stop-color="{hexc(bot)}"/>'
            f'</linearGradient>')
    return grad, '\n  '.join(out)


def write(name, text):
    with open(os.path.join(OUT, name), 'w', encoding='utf-8', newline='\n') as f:
        f.write(text)


def svgs():
    g, body = mark_svg_body(0, 0, 512)
    write('mark.svg', f'<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 512 512">\n<defs>{g}</defs>\n  {body}\n</svg>\n')
    g, body = mark_svg_body(512 * 0.12, 512 * 0.12, 512 * 0.76)
    write('icon.svg', f'<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 512 512">\n<defs>{g}'
                      f'<linearGradient id="t" x1="0" y1="0" x2="0" y2="1"><stop offset="0" stop-color="{hexc(TILE_TOP)}"/>'
                      f'<stop offset="1" stop-color="{hexc(TILE_BOT)}"/></linearGradient></defs>\n'
                      f'  <rect width="512" height="512" rx="{512 * 0.22:.1f}" fill="url(#t)"/>\n  {body}\n</svg>\n')
    for name, word, top in (('logo.svg', '#eef3f5', ICE), ('logo-light.svg', '#1a2328', (90, 190, 185))):
        g, body = mark_svg_body(0, 0, 120, top=top)
        write(name, f'<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 460 120">\n<defs>{g}</defs>\n  {body}\n'
                    f'  <text x="138" y="80" font-family="Segoe UI, Inter, Arial, sans-serif" font-weight="600" font-size="62">'
                    f'<tspan fill="{hexc(TEAL)}">gib</tspan><tspan fill="{word}">Audio</tspan></text>\n</svg>\n')


def pngs():
    from PIL import Image, ImageDraw

    def render(size, tile=True):
        ss = 4
        n = size * ss
        img = Image.new('RGBA', (n, n), (0, 0, 0, 0))
        d = ImageDraw.Draw(img)
        if tile:
            grad = Image.new('RGBA', (n, n))
            gd = ImageDraw.Draw(grad)
            for y in range(n):
                t = y / n
                gd.line([(0, y), (n, y)], fill=tuple(int(a + (b - a) * t) for a, b in zip(TILE_TOP, TILE_BOT)) + (255,))
            m = Image.new('L', (n, n), 0)
            ImageDraw.Draw(m).rounded_rectangle([0, 0, n - 1, n - 1], radius=int(n * 0.22), fill=255)
            img.paste(grad, (0, 0), m)
            x0, sz = n * 0.12, n * 0.76
        else:
            x0, sz = 0, n
        tiny = size < 28
        ls, hw = lines(tiny)
        cy = x0 + sz / 2
        th = max(ss, sz * 0.03)
        for xa, xb in ((0, 0.07), (0.93, 1.0)):
            d.rectangle([x0 + xa * sz, cy - th / 2, x0 + xb * sz, cy + th / 2], fill=TEAL + (130,))
        w = max(hw * 2 * sz * (0.86 if tile else 1), 1.2 * ss)
        for cx, hh in ls:
            x = x0 + cx * sz
            top, bot = cy - hh * sz, cy + hh * sz
            for y in range(int(top), int(bot) + 1):
                t = (y - (cy - 0.46 * sz)) / (0.92 * sz)
                t = min(max(t, 0), 1)
                c = tuple(int(a + (b - a) * t) for a, b in zip(ICE, TEAL)) + (255,)
                # rounded caps
                dy = max(top + w / 2 - y, y - (bot - w / 2), 0)
                half = (max((w / 2) ** 2 - dy * dy, 0)) ** 0.5
                if half > 0:
                    d.line([(x - half, y), (x + half, y)], fill=c)
        return img.resize((size, size), Image.LANCZOS)

    for s in (256, 64, 48, 32, 24, 16):
        render(s).save(os.path.join(OUT, f'icon-{s}.png'))
    render(512, tile=False).save(os.path.join(OUT, 'mark-512.png'))
    # preview: icons on dark and light, mark on dark
    pv = Image.new('RGBA', (900, 300), (16, 19, 24, 255))
    ImageDraw.Draw(pv).rectangle([450, 0, 900, 300], fill=(240, 243, 245, 255))
    for base in (0, 450):
        x = base + 30
        for s in (256, 64, 48, 32, 16):
            ic = Image.open(os.path.join(OUT, f'icon-{s}.png'))
            if s == 256:
                ic = ic.resize((160, 160), Image.LANCZOS)
            pv.alpha_composite(ic, (x, 150 - ic.size[1] // 2))
            x += ic.size[0] + 24
    pv.save(os.path.join(OUT, 'preview.png'))


if __name__ == '__main__':
    os.makedirs(OUT, exist_ok=True)
    svgs()
    pngs()
    print('wrote', os.path.normpath(OUT))
