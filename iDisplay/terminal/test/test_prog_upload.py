#!/usr/bin/env python3
"""tools/prog_upload.py against the real xShell on a pseudo-terminal
(shell_pty_host): a login, uploads of several sizes saved byte for byte,
--run, a wrong password refused, and --print's lines. Skipped without
pyserial.

    python3 test_prog_upload.py <shell_pty_host> [<mpy-cross>]
"""
import os
import random
import subprocess
import sys
import tempfile
import zlib

HERE = os.path.dirname(os.path.abspath(__file__))
TOOL = os.path.join(HERE, "..", "tools", "prog_upload.py")
failures = 0


def check(ok, what):
    global failures
    print("  %s  %s" % ("ok  " if ok else "FAIL", what))
    if not ok:
        failures += 1


def main():
    try:
        import serial  # noqa: F401
    except ImportError:
        print("pyserial not installed: skipped")
        return 0
    host = sys.argv[1]
    tmp = tempfile.mkdtemp(prefix="prog_upload_test_")
    env = dict(os.environ, PTY_PASSWORD="hostpass123", UPLOAD_PW="hostpass123")
    h = subprocess.Popen([host, tmp, "60"], stdout=subprocess.PIPE, stderr=subprocess.PIPE, env=env, text=True)
    port = h.stdout.readline().strip()
    check(port.startswith("/dev/"), "the host's terminal: " + port)
    rng = random.Random(7)
    base = ["--port", port, "--user", "root", "--password-env", "UPLOAD_PW"]
    for n in (1, 35, 36, 37, 1000, 6000):
        data = bytes([0x4D]) + bytes(rng.randrange(256) for _ in range(n - 1))
        f = os.path.join(tmp, "in%d.mpy" % n)
        with open(f, "wb") as fh:
            fh.write(data)
        r = subprocess.run([sys.executable, TOOL, f, "--name", "p%d" % n] + base, env=env,
                           capture_output=True, text=True, timeout=120)
        out = os.path.join(tmp, "p%d.mpy" % n)
        saved = os.path.exists(out) and open(out, "rb").read() == data
        check(r.returncode == 0 and saved and ("saved p%d, %d bytes" % (n, n)) in r.stdout,
              "%d bytes: saved byte for byte" % n)
        if not saved:
            print(r.stdout, r.stderr)
    # --run.
    r = subprocess.run([sys.executable, TOOL, os.path.join(tmp, "in35.mpy"), "--name", "go", "--run"] + base,
                       env=env, capture_output=True, text=True, timeout=60)
    ran = open(os.path.join(tmp, "ran")).read() if os.path.exists(os.path.join(tmp, "ran")) else ""
    check(r.returncode == 0 and "starting go" in r.stdout and ran == "go", "--run: prog run after the save")
    # A wrong password: refused, nothing saved.
    bad = dict(env, UPLOAD_PW="wrongpass99")
    r = subprocess.run([sys.executable, TOOL, os.path.join(tmp, "in35.mpy"), "--name", "nope"] + base,
                       env=bad, capture_output=True, text=True, timeout=60)
    check(r.returncode != 0 and "not logged in" in r.stderr and not os.path.exists(os.path.join(tmp, "nope.mpy")),
          "a wrong password: not logged in, nothing sent")
    check("wrongpass99" not in r.stdout + r.stderr, "the password isn't printed")
    # --print: the dialogue, checkable by hand.
    data = open(os.path.join(tmp, "in1000.mpy"), "rb").read()
    r = subprocess.run([sys.executable, TOOL, os.path.join(tmp, "in1000.mpy"), "--name", "x", "--print"],
                       capture_output=True, text=True, timeout=30)
    lines = r.stdout.split()
    first = r.stdout.splitlines()[0]
    import base64
    body = b"".join(base64.b64decode(l) for l in r.stdout.splitlines()[1:-1])
    check(first == "prog put x 1000 %08x" % (zlib.crc32(data) & 0xFFFFFFFF) and body == data and lines[-1] == "." and
          max(len(l) for l in r.stdout.splitlines()[1:-1]) == 48, "--print: the command, 48 character lines, '.'")
    # A .py compiled on the way, if mpy-cross was given.
    if len(sys.argv) > 2:
        py = os.path.join(tmp, "blink.py")
        with open(py, "w") as fh:
            fh.write("import plc\nprint('blink')\n")
        r = subprocess.run([sys.executable, TOOL, py, "--mpy-cross", sys.argv[2]] + base, env=env,
                           capture_output=True, text=True, timeout=60)
        out = os.path.join(tmp, "blink.mpy")
        check(r.returncode == 0 and os.path.exists(out) and open(out, "rb").read()[:2] == b"M\x06",
              "a .py compiled by mpy-cross, then saved (mpy v6)")
    h.terminate()
    err = h.communicate(timeout=10)[1]
    check("rx dropped 0" in err, "the shell's ring never overflowed (%s)" % err.strip())
    print("%d failure(s)" % failures)
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
