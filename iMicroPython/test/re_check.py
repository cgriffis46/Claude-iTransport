#!/usr/bin/env python3
"""MicroPython's re as iMicroPython builds it, against CPython's re.

    python3 test/re_check.py <re_check_host> [--cases N] [--seed S]

Random patterns of what re1.5 reads (characters, \\d, classes, '.', groups
that capture or not, alternation, ^ $, ? * + and {m}, {m,}, {m,n}, greedy
and lazy) and random subjects; each case through re_check_host and through
CPython, compared: the match's and the search's span of every group, or the
pattern refused. Our refusals CPython doesn't make are allowed only where
upy_re_expand.h says so (a capturing group with {m,n} other than {1}; an
expansion past UPY_RE_EXPANDED_MAX). Cases the budget or the stack stopped are counted, not compared
(re1.5 loops on a repeated group that can match nothing, (a*)*). Exit 1 on
any difference. Stdlib only.
"""
import argparse
import os
import random
import re
import subprocess
import sys
import tempfile

ALLOWED_OURS = ("a capturing group can't take {m,n}", "pattern too long once")


def gen_atom(rnd, depth):
    k = rnd.random()
    if depth < 3 and k < 0.2:
        body = gen_seq(rnd, depth + 1)
        return ("(?:" if rnd.random() < 0.5 else "(") + body + ")"
    return rnd.choice(["a", "b", "1", "\\d", "[ab]", "[^a]", "[a-b1]", ".", "\\.", "{", "}"])


def gen_quant(rnd):
    k = rnd.random()
    if k < 0.45:
        return ""
    q = rnd.choice(["?", "*", "+", "{m}", "{m,}", "{m,n}", "{,n}"])
    m = rnd.randint(0, 3)
    n = m + rnd.randint(0, 4)
    q = q.replace("m", str(m)).replace("n", str(n))
    if rnd.random() < 0.25:
        q += "?"
    return q


def gen_seq(rnd, depth):
    parts = []
    for _ in range(rnd.randint(1, 4)):
        if rnd.random() < 0.08:
            parts.append(rnd.choice(["^", "$"]))
            continue
        atom = gen_atom(rnd, depth)
        if atom in ("{", "}"):
            parts.append("\\" + atom if rnd.random() < 0.5 else atom + "x")
            continue
        parts.append(atom + gen_quant(rnd))
    s = "".join(parts)
    if rnd.random() < 0.15:
        s += "|" + gen_seq(rnd, depth + 1) if depth < 3 else ""
    return s


def spans(m):
    if m is None:
        return "-"
    return ",".join("%d:%d" % m.span(i) for i in range(m.re.groups + 1))


def cpython(pat, s):
    try:
        r = re.compile(pat)
    except re.error as e:
        return "E " + str(e)
    return "M %s %s" % (spans(r.match(s)), spans(r.search(s)))


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("host")
    ap.add_argument("--cases", type=int, default=20000)
    ap.add_argument("--seed", type=int, default=1)
    args = ap.parse_args()
    rnd = random.Random(args.seed)
    cases = []
    while len(cases) < args.cases:
        pat = gen_seq(rnd, 0)
        subj = "".join(rnd.choice("ab1.") for _ in range(rnd.randint(0, 8)))
        cases.append((pat, subj))
    # Hand-picked: the GS1 shape that needs 16-bit jumps, wide ranges.
    cases += [(r"^\(01\)\d{14}\(10\)[0-9A-Za-z]{1,20}$", "(01)09506000134352(10)" + "A1" * k) for k in range(0, 12)]
    cases += [(r"^(?:ab){0,40}$", "ab" * k) for k in (0, 1, 39, 40, 41)]
    cases += [(r"[a-b1]{2,30}?1", "ab" * 14 + "1")]
    with tempfile.TemporaryDirectory() as tmp:
        path = os.path.join(tmp, "cases.txt")
        with open(path, "w") as f:
            for p, s in cases:
                f.write(p + "\t" + s + "\n")
        out = subprocess.run([args.host, path], capture_output=True, text=True, timeout=600)
    if out.returncode != 0:
        print(out.stderr)
        return 1
    lines = out.stdout.splitlines()
    if len(lines) != len(cases):
        print("re_check_host gave %d lines for %d cases" % (len(lines), len(cases)))
        return 1
    bad = stopped = refused_ok = compared = 0
    for (p, s), ours in zip(cases, lines):
        theirs = cpython(p, s)
        if ours == "B":
            stopped += 1
            continue
        if ours.startswith("E") and theirs.startswith("E"):
            compared += 1
            continue
        if ours.startswith("E") and any(a in ours for a in ALLOWED_OURS):
            refused_ok += 1
            continue
        compared += 1
        if ours != theirs:
            bad += 1
            if bad <= 20:
                print("DIFF %r on %r\n  ours:    %s\n  CPython: %s" % (p, s, ours, theirs))
    print("re_check: %d cases, %d compared, %d differ, %d refused as documented, %d stopped by the budget"
          % (len(cases), compared, bad, refused_ok, stopped))
    return 1 if bad or stopped > len(cases) // 20 else 0


if __name__ == "__main__":
    sys.exit(main())
