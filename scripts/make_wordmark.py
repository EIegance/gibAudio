"""Renders the header wordmark (assets/logo/wordmark.svg, the owner's drawing) into
white alpha masks the UI tints per theme: "gib" (accent) and "Audio" (text) are separate
images on the same canvas. Pre-rendered at each UI scale's pixel height so the header is
crisp without mipmaps. Writes src/ui/res/logo/wm-<h>-gib.png / wm-<h>-audio.png.

    python scripts/make_wordmark.py      (needs: pip install resvg-py)
"""
import os, re
import resvg_py

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
SRC = os.path.join(ROOT, "assets", "logo", "wordmark.svg")
OUT = os.path.join(ROOT, "src", "ui", "res", "logo")
HEIGHTS = [26, 33, 39, 46, 52, 65, 78]   # 26 px at UI scale 1, 1.25, 1.5, 1.75, 2, 2.5, 3 (keep in sync with App.cpp)
GIB_PATHS = 3                           # the first three paths are g, i, b

svg = open(SRC, encoding="utf-8").read()
svg = re.sub(r"fill:\s*#[0-9a-fA-F]+", "fill: #ffffff", svg)
paths = re.findall(r"<path [^>]*/>", svg)
assert len(paths) == 8, len(paths)

def only(keep):
    s = svg
    for i, p in enumerate(paths):
        if i not in keep:
            s = s.replace(p, "", 1)
    return s

vb = [float(v) for v in re.search(r'viewBox="([^"]+)"', svg).group(1).split()]
os.makedirs(OUT, exist_ok=True)
for h in HEIGHTS:
    w = round(h * vb[2] / vb[3])
    for name, keep in (("gib", range(GIB_PATHS)), ("audio", range(GIB_PATHS, len(paths)))):
        png = resvg_py.svg_to_bytes(svg_string=only(set(keep)), width=w, height=h)
        open(os.path.join(OUT, f"wm-{h}-{name}.png"), "wb").write(bytes(png))
print("wrote", len(HEIGHTS) * 2, "masks to", OUT)
