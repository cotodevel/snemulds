#!/usr/bin/env python3
"""
Mutation testing of the GSU core: how good are the self-contained tests?

Each "mutant" is gsu.c with one small error injected (an operator swapped,
a constant altered, a statement removed, a condition inverted). A mutant is
"killed" when test_unit or test_golden fails on it. Mutants that survive
point at behaviour the tests do not pin down - or at a change that makes no
observable difference (an "equivalent" mutant).

    python3 mutation.py [-j jobs] [--only LINE[-LINE]] [--list]

Needs gcc (or $CC) and nothing else. Takes a few minutes.
"""
import argparse
import concurrent.futures
import os
import re
import shutil
import subprocess
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
CORE = os.path.join(HERE, "..", "gsu.c")
CC = os.environ.get("CC", "gcc")
CFLAGS = ["-O1", "-std=c99", "-w", "-DGSU_COVERAGE", "-I", os.path.join(HERE, "..")]
TIMEOUT = 20

DECL = re.compile(r"^\s*(static|const|uint8_t|uint16_t|uint32_t|int32_t|int|gsu_\w+|typedef|struct|extern|#)")

# (name, regex, replacement) - applied to one occurrence at a time
OPERATORS = [
    ("+ -> -",   re.compile(r"(?<![+\-=<>!&|^*/])\+(?![+=])"), "-"),
    ("- -> +",   re.compile(r"(?<![+\-=<>!&|^*/])-(?![\-=>])"), "+"),
    ("& -> |",   re.compile(r"(?<!&)&(?![&=])"), "|"),
    ("| -> &",   re.compile(r"(?<!\|)\|(?![|=])"), "&"),
    ("&& -> ||", re.compile(r"&&"), "||"),
    ("|| -> &&", re.compile(r"\|\|"), "&&"),
    ("<< -> >>", re.compile(r"<<(?!=)"), ">>"),
    (">> -> <<", re.compile(r">>(?!=)"), "<<"),
    ("== -> !=", re.compile(r"=="), "!="),
    ("!= -> ==", re.compile(r"!="), "=="),
    ("< -> <=",  re.compile(r"(?<![<>=!\-])<(?![<=])"), "<="),
    ("<= -> <",  re.compile(r"(?<![<>])<=(?!=)"), "<"),
    ("> -> >=",  re.compile(r"(?<![<>=!\-])>(?![>=])"), ">="),
    (">= -> >",  re.compile(r"(?<![<>])>=(?!=)"), ">"),
    ("^ -> &",   re.compile(r"\^(?!=)"), "&"),
    ("! removed", re.compile(r"!(?=[\w(])"), ""),
    ("~ removed", re.compile(r"~"), ""),
]
HEX = re.compile(r"\b0x([0-9A-Fa-f]+)u?\b")
DEC = re.compile(r"(?<![\w.])(\d+)u?(?![\w.x])")
SIMPLE_STMT = re.compile(r"^\s*[A-Za-z_*(][^;{}]*;\s*(/\*.*\*/)?\s*$")
IF_LINE = re.compile(r"^(\s*(?:else )?if \()(.*)(\)\s*(?:/\*.*\*/)?\s*)$")


def strip_comment(line):
    """Returns (code, comment) for a line with at most one trailing /* */."""
    i = line.find("/*")
    return (line, "") if i < 0 else (line[:i], line[i:])


def eligible_lines(lines):
    """Indices of the lines that are compiled in the default build and hold code."""
    out = []
    in_comment = False
    skip_stack = []     # for #ifdef GSU_LEGACY_COMPAT / GSU_COVERAGE
    for i, line in enumerate(lines):
        s = line.strip()
        if in_comment:
            if "*/" in s:
                in_comment = False
            continue
        if s.startswith("/*") and "*/" not in s:
            in_comment = True
            continue
        if s.startswith("#"):
            if s.startswith("#ifdef GSU_LEGACY_COMPAT") or s.startswith("#ifdef GSU_COVERAGE"):
                skip_stack.append(True)
            elif s.startswith("#ifndef GSU_LEGACY_COMPAT"):
                skip_stack.append(False)
            elif s.startswith("#if"):
                skip_stack.append(None)
            elif s.startswith("#else") and skip_stack and skip_stack[-1] is not None:
                skip_stack[-1] = not skip_stack[-1]
            elif s.startswith("#endif") and skip_stack:
                skip_stack.pop()
            if not s.startswith("#define"):
                continue
            # one-line #define: the body is code worth mutating
        if any(x for x in skip_stack if x):
            continue
        if not s or s.startswith("/*") or s.startswith("*") or s in ("{", "}", "};"):
            continue
        if "COVER(" in s or s.startswith("case ") and s.endswith(":"):
            continue
        out.append(i)
    return out


def mutants_of(line):
    """Yields (description, new_line) for one source line."""
    code, comment = strip_comment(line.rstrip("\n"))
    is_define = code.lstrip().startswith("#define")
    head = ""
    if is_define:
        m = re.match(r"(\s*#define\s+\w+(?:\([^)]*\))?)(.*)$", code)
        if not m:
            return
        head, code = m.group(1), m.group(2)

    def emit(desc, new_code):
        if new_code != code:
            yield desc, head + new_code + comment + "\n"

    for name, rx, repl in OPERATORS:
        for m in rx.finditer(code):
            # '*' in "(const uint8_t *)" etc. is left alone; '&' address-of is mutated harmlessly
            yield from emit(name, code[:m.start()] + repl + code[m.end():])
    for m in HEX.finditer(code):
        v = int(m.group(1), 16)
        nv = (v ^ (v & -v)) if v else 1
        yield from emit("0x%X -> 0x%X" % (v, nv), code[:m.start()] + ("0x%X" % nv) + code[m.end():])
    if not DECL.match(code) or is_define:
        for m in DEC.finditer(code):
            if code[max(0, m.start() - 2):m.start()] == "0x":
                continue
            v = int(m.group(1))
            yield from emit("%d -> %d" % (v, v + 1), code[:m.start()] + str(v + 1) + code[m.end():])
    if (not is_define and SIMPLE_STMT.match(code) and not DECL.match(code)
            and not code.rstrip().endswith("\\")
            and not re.match(r"^\s*(break|continue|return|goto)\b", code)):
        indent = code[:len(code) - len(code.lstrip())]
        yield from emit("statement removed", indent + ";")
    if re.match(r"^\s*continue;", code):
        yield from emit("continue -> break", code.replace("continue;", "break;"))
    m = IF_LINE.match(code)
    if m and code.count("(") == code.count(")"):
        yield from emit("condition inverted", m.group(1) + "!(" + m.group(2) + ")" + m.group(3))


def run_mutant(args):
    idx, lineno, desc, source, work = args
    src = os.path.join(work, "m%d.c" % idx)
    obj = os.path.join(work, "m%d.o" % idx)
    with open(src, "w") as f:
        f.write(source)
    try:
        if subprocess.run([CC] + CFLAGS + ["-c", src, "-o", obj],
                          stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL).returncode != 0:
            return idx, lineno, desc, "invalid"
        for test in ("test_unit", "test_golden"):
            exe = os.path.join(work, "m%d_%s" % (idx, test))
            if subprocess.run([CC, os.path.join(work, test + ".o"), obj, "-o", exe],
                              stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL).returncode != 0:
                return idx, lineno, desc, "invalid"
            try:
                rc = subprocess.run([exe], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL,
                                    timeout=TIMEOUT).returncode
            except subprocess.TimeoutExpired:
                rc = -1
            finally:
                if os.path.exists(exe):
                    os.remove(exe)
            if rc != 0:
                return idx, lineno, desc, "killed by " + test
        return idx, lineno, desc, "SURVIVED"
    finally:
        for p in (src, obj):
            if os.path.exists(p):
                os.remove(p)


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("-j", type=int, default=os.cpu_count() or 2)
    ap.add_argument("--only", help="restrict to a line or a range of lines of gsu.c, e.g. 420-470")
    ap.add_argument("--list", action="store_true", help="list the mutants without running them")
    opt = ap.parse_args()

    with open(CORE) as f:
        lines = f.readlines()
    lo, hi = 1, len(lines)
    if opt.only:
        parts = opt.only.split("-")
        lo = int(parts[0])
        hi = int(parts[-1])

    jobs = []
    for i in eligible_lines(lines):
        if not lo <= i + 1 <= hi:
            continue
        seen = set()
        for desc, new_line in mutants_of(lines[i]):
            if new_line in seen:
                continue
            seen.add(new_line)
            jobs.append((i + 1, desc, new_line))

    if opt.list:
        for lineno, desc, new_line in jobs:
            print("%4d  %-20s %s" % (lineno, desc, new_line.strip()))
        print(len(jobs), "mutants")
        return 0

    work = tempfile.mkdtemp(prefix="gsu-mutation-")
    try:
        for test in ("test_unit", "test_golden"):
            subprocess.check_call([CC] + CFLAGS + ["-c", os.path.join(HERE, test + ".c"),
                                                   "-o", os.path.join(work, test + ".o")])
        # sanity: the unmodified core must pass
        base = run_mutant((0, 0, "unmodified", "".join(lines), work))
        if base[3] != "SURVIVED":
            print("the unmodified core does not pass the tests:", base[3])
            return 2

        tasks = []
        for n, (lineno, desc, new_line) in enumerate(jobs, 1):
            src = lines[:lineno - 1] + [new_line] + lines[lineno:]
            tasks.append((n, lineno, desc, "".join(src), work))

        results = []
        with concurrent.futures.ThreadPoolExecutor(max_workers=opt.j) as pool:
            for k, r in enumerate(pool.map(run_mutant, tasks), 1):
                results.append(r)
                if k % 100 == 0:
                    print("  ... %d / %d" % (k, len(tasks)), file=sys.stderr)
    finally:
        shutil.rmtree(work, ignore_errors=True)

    killed = [r for r in results if r[3].startswith("killed")]
    invalid = [r for r in results if r[3] == "invalid"]
    survived = [r for r in results if r[3] == "SURVIVED"]
    by_unit = sum(1 for r in killed if r[3].endswith("test_unit"))
    valid = len(killed) + len(survived)

    for _, lineno, desc, _ in survived:
        print("SURVIVED  line %4d  %-20s %s" % (lineno, desc, lines[lineno - 1].strip()))
    print()
    print("%d mutants: %d did not compile, %d valid" % (len(results), len(invalid), valid))
    print("killed: %d (%.1f%%), of which %d by the unit tests alone; survived: %d"
          % (len(killed), 100.0 * len(killed) / max(valid, 1), by_unit, len(survived)))
    return 0


if __name__ == "__main__":
    sys.exit(main())
