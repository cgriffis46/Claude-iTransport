#!/usr/bin/env python3
"""barcode_node with --script, end to end on this machine: the still images
in test/images read, a customer's MicroPython program (test/scripts, built
by test/scripts/build.sh) choosing which reads go on, printed (--no-mqtt
--print). No broker needed; barcode_node_mqtt_test sends one run through
mosquitto too.

    barcode_node_script_test.py <barcode_node> <test/images> <test/scripts>

Checks:
  - gtin_lot.mpy: only the GTINs (12 to 14 digits) and the box label go on,
    labelled, numbered 1..n; the program's print() reaches the log; the
    summary counts every read in and the ones accepted;
  - fails.mpy: the read it accepted before failing goes on, the traceback is
    logged, every read after it is dropped (never sent unfiltered);
  - a file that isn't a .mpy is refused at start (status 1).
Stdlib only.
"""
import json
import os
import subprocess
import sys

failures = 0
checks = 0


def check(ok, what):
    global failures, checks
    checks += 1
    print(("  ok    " if ok else "  FAIL  ") + what, flush=True)
    if not ok:
        failures += 1


def run(node, images, script, *extra):
    r = subprocess.run([node, "--images", images, "--no-mqtt", "--print", "--image-fps", "20",
                        "--script", script, *extra],
                       stdout=subprocess.PIPE, stderr=subprocess.PIPE, timeout=60, text=True)
    events = [json.loads(l) for l in r.stdout.splitlines() if l.startswith("{")]
    return r, events


def main():
    if len(sys.argv) != 4:
        print(__doc__)
        return 2
    node, images, scripts = sys.argv[1:]

    expected = []
    with open(os.path.join(images, "expected.txt"), encoding="utf-8") as f:
        for line in f:
            name, fmt, text = line.rstrip("\n").split("|")
            if name.endswith(".pgm"):
                expected.append((fmt, text))
    gtin = [(f, t) for f, t in expected if t.isdigit() and 12 <= len(t) <= 14]
    lot = [(f, t) for f, t in expected if t.startswith("BOX-") or t.startswith("PALLET-")]

    print("gtin_lot.mpy: GTINs and box labels go on, labelled")
    r, ev = run(node, images, os.path.join(scripts, "gtin_lot.mpy"))
    check(r.returncode == 0, "ends by itself after the images (status %d)" % r.returncode)
    got = sorted((e["format"], e["text"], e.get("label")) for e in ev)
    want = sorted([(f, t, "gtin") for f, t in gtin] + [(f, t, "lot") for f, t in lot])
    check(got == want, "the reads it accepted, labelled (%d of %d read)" % (len(ev), len(expected)))
    if got != want:
        print("    got:", got)
        print("    want:", want)
    check([e["seq"] for e in ev] == list(range(1, len(ev) + 1)), "numbered 1..n: no gap for a read passed over")
    passed = [t for f, t in expected if (f, t) not in gtin + lot]
    check(all(("script: passed over %s %s" % (f, t)) in r.stderr for f, t in expected if t in passed),
          "its print() lines in the log")
    check("script: %d reads in, %d accepted, 0 dropped" % (len(expected), len(want)) in r.stderr,
          "the summary: every read in, the accepted counted")

    print("fails.mpy: a program that fails")
    r, ev = run(node, images, os.path.join(scripts, "fails.mpy"))
    check(r.returncode == 0, "the node carries on and ends (status %d)" % r.returncode)
    check(len(ev) == 1 and ev[0]["seq"] == 1, "the read it accepted first goes on, nothing after")
    check("script error" in r.stderr and "ZeroDivisionError" in r.stderr, "the failure and traceback are logged")
    check("reads are dropped until the node restarts" in r.stderr, "and what that means")
    check("script: %d reads in, 1 accepted, %d dropped" % (len(expected), len(expected) - 1) in r.stderr,
          "the rest counted as dropped")

    print("not a .mpy")
    r, ev = run(node, images, os.path.join(scripts, "gtin_lot.py"))
    check(r.returncode == 1 and "isn't a .mpy" in r.stderr and not ev, "refused at start")

    print("%d passed, %d failed" % (checks - failures, failures))
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
