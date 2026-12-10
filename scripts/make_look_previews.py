"""Renders a preview of every UI style for the setup wizard's look picker.

    python scripts/make_look_previews.py build/dev/GibAudio.exe

Writes src/ui/res/looks/look-<n>.png (embedded in the exe by src/ui/res/app.rc).
Rerun after changing a style's look. Needs Pillow.
"""
import os, re, subprocess, sys, tempfile
from PIL import Image

W = 480   # stored width; the wizard draws them at up to this size
exe = os.path.abspath(sys.argv[1] if len(sys.argv) > 1 else 'build/dev/GibAudio.exe')
root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
out = os.path.join(root, 'src', 'ui', 'res', 'looks')
os.makedirs(out, exist_ok=True)
# one table row per style in Theme.cpp: {"Name", "description", builder},
theme = open(os.path.join(root, 'src', 'ui', 'Theme.cpp'), encoding='utf-8').read()
count = len(re.findall(r'^\s+\{"[^"]+", "[^"]*", \w+\},', theme, re.M))
with tempfile.TemporaryDirectory() as tmp:
    for i in range(count):
        shot = os.path.join(tmp, f'{i}.png')
        subprocess.run([exe, '--demo', '--style', str(i), '--module', 'eq', '--snapshot', shot], check=True)
        im = Image.open(shot).convert('RGB')
        im = im.resize((W, round(im.height * W / im.width)), Image.LANCZOS)
        im.save(os.path.join(out, f'look-{i}.png'), optimize=True)
n = count
print(f'{n} previews in {out}')
