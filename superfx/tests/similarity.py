"""Token n-gram overlap between a new C file and reference C files.
usage: similarity.py NEW.c REF.c [REF.c ...] -- BASELINE.c [...]
For each n, prints the share of NEW's distinct n-grams that also occur in
the references, with raw tokens and with identifiers/numbers abstracted."""
import re, sys

TOK = re.compile(r'[A-Za-z_]\w*|0[xX][0-9a-fA-F]+|\d+|"(?:\\.|[^"\\])*"|\'(?:\\.|[^\'\\])*\'|[^\s\w]')
KEYWORDS = set("""auto break case char const continue default do double else enum extern float for goto if
int long register return short signed sizeof static struct switch typedef union unsigned void volatile while
uint8_t uint16_t uint32_t int8_t int16_t int32_t define ifdef ifndef endif include""".split())

def tokens(path, abstract):
    src = open(path, encoding="latin-1").read()
    src = re.sub(r'/\*.*?\*/', ' ', src, flags=re.S)
    src = re.sub(r'//[^\n]*', ' ', src)
    out = []
    for t in TOK.findall(src):
        if abstract:
            if t[0].isalpha() or t[0] == '_':
                t = t if t in KEYWORDS else 'ID'
            elif t[0].isdigit():
                t = 'NUM'
            elif t[0] in '"\'':
                t = 'STR'
        out.append(t)
    return out

def grams(toks, n):
    return {tuple(toks[i:i + n]) for i in range(len(toks) - n + 1)}

args = sys.argv[1:]
split = args.index('--')
new, refs, base = args[0], args[1:split], args[split + 1:]
for abstract in (False, True):
    print("identifiers and numbers abstracted" if abstract else "raw tokens")
    tn = tokens(new, abstract)
    for n in (6, 10, 16, 24):
        gn = grams(tn, n)
        row = []
        for group in (refs, base):
            gr = set()
            for p in group:
                gr |= grams(tokens(p, abstract), n)
            row.append(100.0 * len(gn & gr) / max(1, len(gn)))
        print("  n=%2d  %5d n-grams   in legacy: %5.1f %%   in unrelated baseline: %5.1f %%" % (n, len(gn), row[0], row[1]))
    # longest common token run with the references
    tr = []
    for p in refs:
        tr += tokens(p, abstract) + ['\0']
    best = 0; lo = 1; hi = 400
    while lo <= hi:
        mid = (lo + hi) // 2
        if grams(tn, mid) & grams(tr, mid):
            best = mid; lo = mid + 1
        else:
            hi = mid - 1
    print("  longest common run with legacy: %d tokens" % best)
    if not abstract and best:
        common = grams(tn, best) & grams(tr, best)
        print("    e.g.: " + " ".join(next(iter(common))))
