#!/usr/bin/env python3
"""Upload a user program to a device's serial shell (xShell's `prog put`).

    python3 prog_upload.py pump.py --port COM5 --user admin --run
    python3 prog_upload.py pump.mpy --port /dev/ttyACM0 --user admin --name pump
    python3 prog_upload.py pump.mpy --print          # the lines, to paste by hand

A .py file is compiled first with mpy-cross (the device's MicroPython is
1.24.1: `pip install mpy-cross==1.24.1.post3`, or --mpy-cross PATH). The
program goes as `prog put <name> <bytes> <crc32>`, then base64 lines of 36
bytes (48 characters), each waited for ("ok <bytes so far>"), then ".". The
device saves it only if the length and CRC-32 match.

Logging in: the password is asked for (getpass) and never stored, printed or
logged; --password-env NAME takes it from an environment variable instead,
for scripts. If the shell is already logged in, that login is used and left
as it was; a login made here is ended with `logout`.

--print writes the lines for pasting into a terminal (PuTTY). Pasted lines
arrive faster than the shell answers them: that works only with a firmware
built with XSHELL_RX_BYTES 256 or more (64 is the default); this script
needs nothing of the kind.

Needs pyserial (`pip install pyserial`) for --port.
"""
import argparse
import base64
import getpass
import os
import re
import shutil
import subprocess
import sys
import tempfile
import time
import zlib

# 36 bytes: 48 base64 characters, 49 with the line end. At 115200 baud they
# arrive in 4.3 ms, within one 10 ms poll of the shell, and fit its 64 byte
# receive ring (a 64 character line, 65 with its end, would not).
LINE_BYTES = 36
NAME_RE = re.compile(r"^[A-Za-z0-9_-]{1,24}$")


def compile_py(path, mpy_cross):
    exe = mpy_cross or shutil.which("mpy-cross")
    out_dir = tempfile.mkdtemp(prefix="prog_upload_")
    out = os.path.join(out_dir, os.path.splitext(os.path.basename(path))[0] + ".mpy")
    cmd = [exe, "-o", out, path] if exe else [sys.executable, "-m", "mpy_cross", "-o", out, path]
    r = subprocess.run(cmd, capture_output=True, text=True)
    if r.returncode != 0:
        sys.exit("mpy-cross failed:\n" + r.stdout + r.stderr)
    with open(out, "rb") as f:
        data = f.read()
    shutil.rmtree(out_dir, ignore_errors=True)
    return data


def lines_for(name, data):
    """The whole dialogue: the command, the data lines, the end."""
    crc = zlib.crc32(data) & 0xFFFFFFFF
    out = ["prog put %s %d %08x" % (name, len(data), crc)]
    for at in range(0, len(data), LINE_BYTES):
        out.append(base64.b64encode(data[at:at + LINE_BYTES]).decode("ascii"))
    out.append(".")
    return out


class Shell:
    """The device's shell over a serial port: send a line, read until a pattern."""

    def __init__(self, port, baud, timeout):
        import serial  # pyserial
        self.s = serial.Serial(port, baud, timeout=0.05)
        self.timeout = timeout
        self.seen = ""

    def send(self, text):
        self.s.write(text.encode("ascii"))
        self.s.flush()

    def until(self, *patterns, timeout=None):
        """Reads until one of the regexes matches what came since the last call.
        Returns (index, text)."""
        end = time.monotonic() + (timeout or self.timeout)
        buf = ""
        while time.monotonic() < end:
            chunk = self.s.read(256)
            if chunk:
                buf += chunk.decode("utf-8", "replace")
                for i, p in enumerate(patterns):
                    if re.search(p, buf):
                        self.seen = buf
                        return i, buf
        self.seen = buf
        return -1, buf


def fail(msg, shell=None):
    if shell is not None and shell.seen:
        msg += "\n--- the device said:\n" + shell.seen.strip()
    sys.exit(msg)


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("file", help="a .mpy (or a .py, compiled with mpy-cross)")
    ap.add_argument("--name", help="the program's name on the device (default: the file's)")
    ap.add_argument("--port", help="the serial port (COM5, /dev/ttyACM0)")
    ap.add_argument("--baud", type=int, default=115200)
    ap.add_argument("--user", help="log in as this user if the shell asks")
    ap.add_argument("--password-env", metavar="NAME", help="take the password from this environment variable")
    ap.add_argument("--run", action="store_true", help="prog run it once saved")
    ap.add_argument("--print", action="store_true", help="only print the lines, for pasting")
    ap.add_argument("--mpy-cross", help="mpy-cross to compile a .py with")
    ap.add_argument("--timeout", type=float, default=5.0, help="seconds to wait for each answer")
    a = ap.parse_args()

    name = a.name or os.path.splitext(os.path.basename(a.file))[0]
    if not NAME_RE.match(name):
        sys.exit("a name is 1 to 24 letters, digits, - or _ (give --name)")
    if a.file.endswith(".py"):
        data = compile_py(a.file, a.mpy_cross)
    else:
        with open(a.file, "rb") as f:
            data = f.read()
    if not data:
        sys.exit("the file is empty")
    if data[0] != ord("M"):
        print("warning: this doesn't look like a .mpy file", file=sys.stderr)
    lines = lines_for(name, data)

    if a.print:
        print("\n".join(lines))
        return
    if not a.port:
        sys.exit("--port or --print")

    sh = Shell(a.port, a.baud, a.timeout)
    # A fresh line: Ctrl-C ends anything half typed (an upload included).
    sh.send("\x03\r")
    i, text = sh.until(r"login: $", r"admin name: $", r"\S+> $")
    logged_in_here = False
    if i == 1:
        fail("the device has no users yet: make the first admin at the terminal first", sh)
    if i == 0:
        if not a.user:
            fail("the shell asks for a login: give --user", sh)
        password = os.environ.get(a.password_env, "") if a.password_env else getpass.getpass(
            "password for %s: " % a.user)
        sh.send(a.user + "\r")
        sh.until(r"password: $")
        sh.send(password + "\r")
        password = None
        i, text = sh.until(r"logged in: .*\r\n\S+> $", r"login incorrect.*", r"locked out.*", timeout=30)
        if i != 0:
            fail("not logged in", sh)
        logged_in_here = True
    elif i < 0:
        fail("no prompt from the shell (port, baud?)", sh)

    sh.send(lines[0] + "\r")
    i, text = sh.until(r"send the base64 lines.*\r\n", r"prog put: .*\r\n", r"unknown command.*\r\n")
    if i != 0:
        fail("prog put refused", sh)
    sent = 0
    total = len(data)
    for line in lines[1:-1]:
        sh.send(line + "\r")
        i, text = sh.until(r"ok (\d+)\r\n", r"upload failed: .*\r\n")
        if i != 0:
            sh.send(".\r")
            fail("upload failed", sh)
        sent = int(re.search(r"ok (\d+)", text).group(1))
        print("\r%d of %d bytes" % (sent, total), end="", flush=True)
    print()
    sh.send(".\r")
    i, text = sh.until(r"not saved.*\r\n", r"saved .*\r\n")
    if i != 1:
        fail("not saved", sh)
    m = re.search(r"(saved .*)\r\n", text)
    print(m.group(1))

    if a.run:
        sh.send("prog run %s\r" % name)
        i, text = sh.until(r"starting .*\r\n", r"prog run: .*\r\n")
        m = re.search(r"(starting .*|prog run: .*)\r\n", text)
        print(m.group(1) if m else "no answer to prog run")
        if i != 0:
            sys.exit(1)
    if logged_in_here:
        sh.send("logout\r")
        sh.until(r"logged out")


if __name__ == "__main__":
    main()
