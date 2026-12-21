"""Compares the "HASH <frame> <wram> <vram>" lines of two runs.
   python hashcmp.py <log or .expected A> <log B>
Prints the first frame where the SNES WRAM or VRAM checksums differ."""
import re
import sys


def hashes(p):
    h = {}
    for raw in open(p, "rb"):
        m = re.search(r"HASH (\d+) ([0-9A-F]{8}) ([0-9A-F]{8})", raw.decode("latin-1"))
        if m:
            h.setdefault(int(m.group(1)), (m.group(2), m.group(3)))
    return h


a, b = hashes(sys.argv[1]), hashes(sys.argv[2])
common = sorted(set(a) & set(b))
print(f"{len(a)} / {len(b)} checksums, {len(common)} common frames")
for f in common:
    if a[f] != b[f]:
        print(f"first difference at frame {f} (wram {'same' if a[f][0] == b[f][0] else 'DIFF'}, "
              f"vram {'same' if a[f][1] == b[f][1] else 'DIFF'})")
        break
else:
    print("identical on all common frames" if common else "nothing to compare")
