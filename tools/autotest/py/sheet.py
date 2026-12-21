"""Puts the pictures of one test run on two builds side by side.
   python sheet.py <root> <test>
Reads <root>/A/<test>/f*_*.png and <root>/B/<test>/, prints the share of the
top screen that differs per picture, writes <root>/sheet_<test>.png
(rows: pictures; columns: A | B | difference in red over B)."""
import glob
import os
import re
import sys
from PIL import Image, ImageChops, ImageDraw

root, test = sys.argv[1:3]


def frame(name):
    return int(re.match(r"f(\d+)", name).group(1))


da, db = os.path.join(root, "A", test), os.path.join(root, "B", test)
names = sorted({os.path.basename(p) for p in glob.glob(os.path.join(da, "f*_*.png")) + glob.glob(os.path.join(db, "f*_*.png"))},
               key=frame)
rows, line = [], []
for s in names:
    pa, pb = os.path.join(da, s), os.path.join(db, s)
    if not (os.path.exists(pa) and os.path.exists(pb)):
        line.append(f"{frame(s)}:only-{'A' if os.path.exists(pa) else 'B'}")
        continue
    a = Image.open(pa).convert("RGB").crop((0, 0, 256, 192))
    b = Image.open(pb).convert("RGB").crop((0, 0, 256, 192))
    r, g, bl = ImageChops.difference(a, b).split()
    d = ImageChops.lighter(ImageChops.lighter(r, g), bl).point(lambda v: 255 if v > 24 else 0)
    pct = 100.0 * d.histogram()[255] / (256 * 192)
    line.append(f"{frame(s)}:{pct:.1f}%")
    dv = Image.composite(Image.new("RGB", a.size, (255, 0, 0)), Image.eval(b, lambda v: v // 3), d)
    rows.append((s, a, b, dv, pct))
for side, dd in (("A", da), ("B", db)):
    logp = os.path.join(dd, "melon.log")
    if not os.path.exists(logp) or b"AUTOTEST end" not in open(logp, "rb").read():
        line.append(f"{side}:did-not-finish")
print(f"{test:22} " + "  ".join(line))
if rows:
    sheet = Image.new("RGB", (3 * 256 + 8, len(rows) * (192 + 14)), (40, 40, 40))
    dr = ImageDraw.Draw(sheet)
    for i, (s, a, b, dv, pct) in enumerate(rows):
        y = i * (192 + 14)
        dr.text((2, y), f"{test} {s[:-4]}  diff {pct:.1f}%   A | B | diff", fill=(255, 255, 0))
        for j, im in enumerate((a, b, dv)):
            sheet.paste(im, (j * 260, y + 14))
    sheet.save(os.path.join(root, f"sheet_{test}.png"))
