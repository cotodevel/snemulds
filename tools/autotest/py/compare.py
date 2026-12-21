"""Compares the pictures of a run with the reference pictures of its test.
   python compare.py <run folder> <refs folder> [update|add]
Only the top DS screen counts (the SNES picture; the bottom one is the menu
of SnemulDS). A picture may have several references (s480.png, s480~2.png
...): loading a save state takes a time that depends on the SD card, and the
game can be one frame off (scroll, blinking colours). The closest one counts.
  update  the pictures of the run become the references (look at them first)
  add     the pictures that differ are added as more references
Writes <run folder>/compare.png: references above, run below.
Prints one line: OK / DIFF / FAIL, then per picture
"<% of the screen that differs>/<% of the worst 32x32 block>"."""
import glob
import os
import re
import sys
from PIL import Image, ImageChops

LIMIT = 0.5        # score above which a picture differs (see diff())

run, refs = sys.argv[1:3]
mode = sys.argv[3] if len(sys.argv) > 3 else ""


def screen(path):
    """Top DS screen of a shot (256x384, both screens)."""
    im = Image.open(path).convert("RGB")
    if im.size != (256, 384):
        sys.exit(print(f"FAIL: {path} is not a 256x384 shot"))
    return im.crop((0, 0, 256, 192))


def diff(im, ref):
    """(share of wrong pixels, share in the worst 32x32 block, score)"""
    r, g, b = ImageChops.difference(im, ref).split()
    d = ImageChops.lighter(ImageChops.lighter(r, g), b).point(lambda v: 255 if v > 24 else 0)
    pc = 100.0 * d.histogram()[255] / (256 * 192)
    # a few wrong tiles are a small share of the screen: look at the worst block too
    block = max(100.0 * d.crop((x, y, x + 32, y + 32)).histogram()[255] / 1024
                for y in range(0, 161, 16) for x in range(0, 225, 16))
    return pc, block, max(pc, block / 10)


def frame(p):
    return int(re.match(r"f(\d+)", os.path.basename(p)).group(1))


shots = sorted(glob.glob(os.path.join(run, "f*_*.png")), key=frame)
logp = os.path.join(run, "melon.log")
log = open(logp, "rb").read().decode("latin-1") if os.path.exists(logp) else ""
crash = re.search(r"ARM[79]: (data abort|prefetch abort|undefined)[^\r\n]*", log)
if "AUTOTEST end" not in log or not shots:
    sys.exit(print("FAIL: did not finish" + (f" ({crash.group(0)})" if crash else "")))
now = {os.path.basename(p).split("_", 1)[1]: screen(p) for p in shots}
if mode != "update" and not glob.glob(os.path.join(refs, "*.png")):
    sys.exit(print("NO REF: no reference pictures yet (check.ps1 <test> -Update)"))

if mode == "update":
    os.makedirs(refs, exist_ok=True)
    for old in glob.glob(os.path.join(refs, "*.png")):
        os.remove(old)
    for n, im in now.items():
        im.save(os.path.join(refs, n))
    sys.exit(print(f"{len(now)} references stored in {refs}"))

out, worst, added = [], 0.0, 0
sheet = Image.new("RGB", (258 * len(now), 388))
for i, (n, im) in enumerate(now.items()):
    stem = n[:-4]
    sheet.paste(im, (258 * i, 196))
    paths = sorted(glob.glob(os.path.join(refs, stem + ".png")) + glob.glob(os.path.join(refs, stem + "~*.png")))
    if not paths:
        out.append(f"{stem}:no-ref"); worst = 100.0
        continue
    (pc, block, score), ref = min(((diff(im, r), r) for r in (Image.open(p).convert("RGB") for p in paths)),
                                  key=lambda t: t[0][2])
    sheet.paste(ref, (258 * i, 0))
    if mode == "add" and score >= LIMIT:
        im.save(os.path.join(refs, f"{stem}~{len(paths) + 1}.png")); added += 1
    worst = max(worst, score)
    out.append(f"{pc:.1f}/{block:.0f}")
sheet.save(os.path.join(run, "compare.png"))
if mode == "add":
    sys.exit(print(f"{added} references added"))
print(f"{'OK  ' if worst < LIMIT else 'DIFF'} {' '.join(out)}")
