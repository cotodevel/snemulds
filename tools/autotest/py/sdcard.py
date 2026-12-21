"""SD card helpers for setup.ps1.

   python sdcard.py cfg <repo> <sd folder>
       writes <sd>/snemul.cfg, the default configuration built into SnemulDS
       (arm9/data/snemul_cfg.bin, LZ77). Without it SnemulDS crashes at boot.

   python sdcard.py roms <roms.txt> <source folder> <sd>/snes
       copies the SNES ROMs of <source folder> (and its subfolders) that the
       tests know (roms.txt) under the name the tests use. A ROM is
       recognised by its CRC32 (without copier header), else by the title in
       its header: another version of the game works with your own reference
       pictures, not with the pictures of somebody else."""
import os
import shutil
import sys
import zlib


def lz77(data):
    """GBA/DS BIOS LZ77 (type 0x10)."""
    assert data[0] == 0x10, "not LZ77"
    size = data[1] | data[2] << 8 | data[3] << 16
    out, i = bytearray(), 4
    while len(out) < size:
        flags = data[i]; i += 1
        for bit in range(8):
            if len(out) >= size:
                break
            if flags & (0x80 >> bit):
                b1, b2 = data[i], data[i + 1]; i += 2
                n, disp = (b1 >> 4) + 3, ((b1 & 15) << 8 | b2) + 1
                for _ in range(n):
                    out.append(out[-disp])
            else:
                out.append(data[i]); i += 1
    return bytes(out)


def rom_info(path):
    d = open(path, "rb").read()
    if len(d) % 1024:
        d = d[len(d) % 1024:]            # copier header
    title = ""
    for off in (0x7FC0, 0xFFC0, 0x40FFC0):
        t = d[off:off + 21]
        if len(t) == 21 and all(32 <= c < 127 for c in t):
            title = t.decode().strip()
            break
    return "%08X" % zlib.crc32(d), title


def roms(listfile, src, dst):
    known = []
    for line in open(listfile, encoding="utf-8"):
        f = line.split("#")[0].split("|")
        if len(f) >= 3:
            known.append(tuple(x.strip() for x in f[:4]) + ("",) * (4 - len(f[:4])))
    os.makedirs(dst, exist_ok=True)
    found = {}
    for root, _, files in os.walk(src):
        for n in files:
            ext = os.path.splitext(n)[1].lower()
            if ext not in (".smc", ".sfc", ".fig", ".swc"):
                continue
            p = os.path.join(root, n)
            crc, title = rom_info(p)
            for game, kcrc, ktitle, name in known:
                exact = crc == kcrc
                if exact or (title and title == ktitle and game not in found):
                    if game in found and not exact:
                        continue
                    found[game] = (p, exact, ext)
    for game, kcrc, ktitle, name in known:
        if game not in found:
            print(f"  {game:9} not found ({name})")
            continue
        p, exact, ext = found[game]
        for old in os.listdir(dst):
            if os.path.splitext(old)[0].upper() == game and os.path.splitext(old)[1].lower() in (".smc", ".sfc", ".fig", ".swc"):
                os.remove(os.path.join(dst, old))
        shutil.copyfile(p, os.path.join(dst, game + ext.upper()))
        print(f"  {game:9} {'' if exact else '(other version) '}{p}")


if __name__ == "__main__":
    if sys.argv[1] == "cfg":
        data = open(os.path.join(sys.argv[2], "arm9", "data", "snemul_cfg.bin"), "rb").read()
        open(os.path.join(sys.argv[3], "snemul.cfg"), "wb").write(lz77(data))
        print("  snemul.cfg written")
    elif sys.argv[1] == "roms":
        roms(*sys.argv[2:5])
