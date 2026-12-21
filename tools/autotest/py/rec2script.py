"""Turn a recorded session log into a replay script.
   python rec2script.py <melon.log> <session script> <out script> [shot every N frames]
Without N the script has no shots: the replay is then exact (compare the
HASH lines with hashcmp.py). A shot holds the 65816 for 3 DS seconds and
the SPC timing moves: the replay stays close but is no longer exact after
the first shot (use shots to look at a difference, not to detect one).
The session script gives the rom/load lines; the log gives the
"INPUT <frame> <hex>" lines SnemulDS printed (arm9/source/autotest.c).
A GUI state load/save during the session cannot be replayed: the replay
stops just before the first one."""
import re, sys

log, src, out = sys.argv[1:4]
every = int(sys.argv[4]) if len(sys.argv) > 4 else 0
head = [l.rstrip() for l in open(src, encoding="utf-8-sig")
        if l.startswith(("rom ", "load "))]
inputs, last, stop = [], 0, None
for raw in open(log, "rb"):
    line = raw.decode("latin-1").strip()
    m = re.search(r"INPUT (\d+) ([0-9A-F]{4})", line)
    if m:
        inputs.append((int(m.group(1)), m.group(2)))
        last = max(last, int(m.group(1)))
    m = re.search(r"HASH (\d+)", line)
    if m:
        last = max(last, int(m.group(1)))
    if stop is None and ("GUI load state: slot" in line or "GUI save state" in line):
        stop = last
if stop is not None:
    print(f"GUI state load/save near frame {stop}: replay cut there")
    inputs = [i for i in inputs if i[0] < stop]
    last = stop
with open(out, "w", newline="\n") as f:
    f.write(f"# Replay of {log} ({len(inputs)} input changes, {last} frames)\n")
    f.write("\n".join(head) + "\n")
    ev = [(fr, f"{fr} keys {k}") for fr, k in inputs]
    if every:
        ev += [(fr, f"{fr} shot r{fr:06d}") for fr in range(every, last, every)]
    for _, l in sorted(ev, key=lambda e: (e[0], "shot" in e[1])):
        f.write(l + "\n")
    f.write(f"{last} shot end\n")   # last picture: compare with the reference
    f.write(f"{last + 1} end\n")
print(f"{out}: {len(inputs)} input changes, {last} frames")
