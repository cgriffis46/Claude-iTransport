#!/usr/bin/env python3
"""Turn Saleae Logic CSV exports back into a timeline of debug lines.

The firmware's debug log (iTransport/itransport/inc/DebugLog.h) sends
text lines on a UART:

    <seq> <ms> <tag> <what>[ <value>...]

Capture that UART with the Async Serial analyser and export its table
as CSV; optionally export the digital channels (the debug pins) as CSV
too. This script joins the bytes back into lines, stamps each with the
analyser's time of its first byte, finds gaps in seq (lines dropped on
the board), and merges in the pin edges, in time order:

    python3 saleae_log.py --serial serial.csv [--digital digital.csv]
        [--pins "0=bus-irq,1=transfer,2=state,3=fault"] [--faults]

--rtc-edge finds where a real-time clock's seconds tick against its 1 Hz
square wave (DS1307 SQW/OUT, DS3231 SQW/INT), and where that square wave
sits against a GPS's PPS. Capture SQW, SCL/SDA (the I2C analyser) and the
PPS while the firmware reads the seconds register quickly (the GPS clock
example's probe mode: every 20 ms), export the I2C table and the digital
channels as CSV, then:

    python3 saleae_log.py --rtc-edge --i2c i2c.csv --digital digital.csv
        --sqw 0 [--pps 3] [--address 0x68] [--register 0x00]

Each read of the seconds register is taken at its last START (the clock
copies its counters to the registers it is read from on a START); two
reads a second apart bracket the tick. The windows are put against the
nearest falling and the nearest rising SQW edge and intersected: the
polarity whose intersection is non-empty and near zero is the one the
seconds follow, to within the read interval.

Formats read (from Saleae's documentation as remembered, not checked
against a real export yet: send one and the parser will be fixed to it):
  - Logic 2 analyser table: a header with "start_time" (or "Time")
    and "data" (or "value") columns, one row per byte.
  - Logic 1 analyser export: "Time [s],Value,Parity Error,Framing Error".
  - Byte values as hex (0x41; the most reliable, set the analyser's
    display radix to hex before exporting) or as single characters,
    including the escapes \\r \\n \\t and quoted 'A'.
  - Digital export: "Time [s],<channel>,<channel>..." with 0/1 values,
    one row per change.
A row whose error column is not empty is reported as a framing error.
  - I2C, Logic 2: "name,type,start_time,duration,ack,address,read,data",
    rows of type start/address/data/stop; Logic 1: "Time [s],Packet ID,
    Address,Data,Read/Write,ACK/NAK", one row per byte. Addresses 7-bit or
    8-bit (0x68 or 0xD0/0xD1).
"""

import argparse
import csv
import re
import sys

# ---- reading the exports ----

_ESCAPES = {"\\r": "\r", "\\n": "\n", "\\t": "\t", "\\0": "\0", "' '": " ", "space": " ",
            "[cr]": "\r", "[lf]": "\n", "cr": "\r", "lf": "\n"}


def _find(header, *names):
    """Index of the first column whose name contains one of names."""
    low = [h.strip().lower() for h in header]
    for name in names:
        for i, h in enumerate(low):
            if h == name:
                return i
    for name in names:
        for i, h in enumerate(low):
            if name in h:
                return i
    return None


def parse_byte(text):
    """A byte from the export's data column, or None if it isn't one."""
    t = text.strip()
    if t == "":
        return None
    if t.lower().startswith("0x"):
        return int(t, 16) & 0xFF
    low = t.lower()
    if low in _ESCAPES:
        return ord(_ESCAPES[low])
    if len(t) >= 3 and t[0] == t[-1] and t[0] in "'\"":
        inner = t[1:-1]
        if inner.lower() in _ESCAPES:
            return ord(_ESCAPES[inner.lower()])
        if len(inner) == 1:
            return ord(inner)
    if len(t) == 1:
        return ord(t)
    return None


def read_serial(path):
    """[(time_s, byte, error_text)] from an analyser export."""
    out = []
    with open(path, newline="") as f:
        rows = list(csv.reader(f))
    if not rows:
        return out
    header = rows[0]
    ti = _find(header, "start_time", "time [s]", "time")
    di = _find(header, "data", "value")
    ei = [i for i, h in enumerate(header) if "error" in h.lower()]
    if ti is None or di is None:
        raise ValueError(f"{path}: no time or data column in header {header}")
    for r in rows[1:]:
        if len(r) <= max(ti, di):
            continue
        b = parse_byte(r[di])
        if b is None:
            continue
        err = ";".join(r[i].strip() for i in ei if i < len(r) and r[i].strip() not in ("", "0", "false", "False"))
        out.append((float(r[ti]), b, err))
    return out


def read_digital(path):
    """[(time_s, channel_name, level)] for every change, from a digital export."""
    out = []
    with open(path, newline="") as f:
        rows = list(csv.reader(f))
    if not rows:
        return out
    header = [h.strip() for h in rows[0]]
    ti = _find(header, "time [s]", "time")
    last = {}
    for r in rows[1:]:
        if len(r) < len(header):
            continue
        t = float(r[ti])
        for i, name in enumerate(header):
            if i == ti:
                continue
            v = r[i].strip()
            if v not in ("0", "1"):
                continue
            level = int(v)
            if last.get(name) != level:
                if name in last:   # the first row is the starting level, not an edge
                    out.append((t, name, level))
                last[name] = level
    return out


def _hexint(text):
    t = text.strip().strip("'\"")
    if t == "":
        return None
    try:
        return int(t, 16) if t.lower().startswith("0x") else int(t)
    except ValueError:
        return None


def read_i2c(path):
    """[(start_time_s, address7, is_read, [data bytes])], one per START
    (a repeated START begins a new one), from an I2C analyser export."""
    with open(path, newline="") as f:
        rows = list(csv.reader(f))
    if not rows:
        return []
    header = rows[0]
    out = []
    ty = _find(header, "type")
    if ty is not None:
        # Logic 2: a row per event
        ti = _find(header, "start_time", "time")
        ai, ri, di = _find(header, "address"), _find(header, "read"), _find(header, "data")
        cur = None
        for r in rows[1:]:
            if len(r) <= ty:
                continue
            kind = r[ty].strip().strip('"').lower()
            if kind == "start":
                cur = [float(r[ti]), None, False, []]
                out.append(cur)
            elif kind == "address" and cur is not None:
                a = _hexint(r[ai]) if ai is not None and ai < len(r) else None
                rd = r[ri].strip().lower() in ("true", "1", "read", "r") if ri is not None and ri < len(r) else False
                if a is not None and a > 0x7F:   # 8-bit form
                    rd = rd or bool(a & 1)
                    a >>= 1
                cur[1], cur[2] = a, rd
            elif kind == "data" and cur is not None:
                b = _hexint(r[di]) if di is not None and di < len(r) else None
                if b is not None:
                    cur[3].append(b & 0xFF)
            elif kind == "stop":
                cur = None
    else:
        # Logic 1: a row per byte, grouped by packet ID and direction
        ti = _find(header, "time [s]", "time")
        pi, ai, di, wi = _find(header, "packet id"), _find(header, "address"), _find(header, "data"), _find(header, "read/write")
        if ti is None or ai is None or di is None:
            raise ValueError(f"{path}: not an I2C export, header {header}")
        key = None
        for r in rows[1:]:
            if len(r) <= max(ti, ai, di):
                continue
            a = _hexint(r[ai])
            rd = wi is not None and wi < len(r) and r[wi].strip().lower().startswith("r")
            if a is not None and a > 0x7F:
                rd = rd or bool(a & 1)
                a >>= 1
            k = (r[pi] if pi is not None else None, a, rd)
            b = _hexint(r[di])
            if k != key:
                out.append([float(r[ti]), a, rd, []])
                key = k
            if b is not None:
                out[-1][3].append(b & 0xFF)
    return [tuple(x) for x in out if x[1] is not None]


# ---- where an RTC's seconds tick ----

def bcd(v):
    return (v >> 4) * 10 + (v & 0x0F)


def seconds_reads(segments, address=0x68, register=0x00):
    """[(time_s, seconds)]: each read of `register` (pointer written first),
    timed at the read's START."""
    out = []
    prev = None
    for seg in segments:
        t, a, rd, data = seg
        if a == address and rd and data and prev is not None:
            pa, prd, pdata = prev[1], prev[2], prev[3]
            if pa == address and not prd and pdata[:1] == [register]:
                out.append((t, bcd(data[0] & 0x7F)))
        prev = seg
    return out


def tick_windows(reads):
    """[(after_s, by_s)]: the seconds ticked after one read and by the next."""
    out = []
    for (t1, s1), (t2, s2) in zip(reads, reads[1:]):
        if s2 == (s1 + 1) % 60 and t2 - t1 < 0.5:
            out.append((t1, t2))
    return out


def edges(digital, channel, level):
    """Times of edges to `level` (0 falling, 1 rising) on a channel."""
    names = {c for _, c, _ in digital}
    ch = None
    for c in names:
        if c == str(channel) or re.search(r"(?:^|\D)" + re.escape(str(channel)) + r"$", c):
            ch = c
    return [t for t, c, lv in digital if c == ch and lv == level]


def _nearest(ts, t):
    best = None
    for e in ts:
        if best is None or abs(e - t) < abs(best - t):
            best = e
    return best


def against(windows, edge_times):
    """(lo, hi, n): every window put against the edge nearest it,
    intersected. lo > hi: the windows disagree (not this edge)."""
    lo, hi, n = -1e9, 1e9, 0
    for a, b in windows:
        e = _nearest(edge_times, (a + b) / 2)
        if e is None or abs((a + b) / 2 - e) > 0.75:
            continue
        lo, hi, n = max(lo, a - e), min(hi, b - e), n + 1
    return lo, hi, n


def fit(xs, ys):
    """Least squares slope and intercept."""
    n = len(xs)
    mx, my = sum(xs) / n, sum(ys) / n
    sxx = sum((x - mx) ** 2 for x in xs)
    sxy = sum((x - mx) * (y - my) for x, y in zip(xs, ys))
    k = sxy / sxx if sxx else 0.0
    return k, my - k * mx


def rtc_edge_report(segments, digital, sqw, pps=None, address=0x68, register=0x00):
    out = []
    reads = seconds_reads(segments, address, register)
    windows = tick_windows(reads)
    out.append(f"{len(reads)} reads of register 0x{register:02X} at 0x{address:02X}, {len(windows)} ticks bracketed")
    if reads:
        gaps = [b - a for (a, _), (b, _) in zip(reads, reads[1:])]
        if gaps:
            out.append(f"read interval: median {sorted(gaps)[len(gaps) // 2] * 1e3:.1f} ms, longest {max(gaps) * 1e3:.1f} ms")
    fall, rise = edges(digital, sqw, 0), edges(digital, sqw, 1)
    out.append(f"SQW: {len(fall)} falling, {len(rise)} rising edges")
    verdict = []
    for name, ts in (("falling", fall), ("rising", rise)):
        lo, hi, n = against(windows, ts)
        if n == 0:
            out.append(f"{name}: no tick near one of these edges")
        elif lo > hi:
            out.append(f"{name}: the {n} windows disagree (lo {lo * 1e3:+.1f} ms > hi {hi * 1e3:+.1f} ms): not this edge")
        else:
            out.append(f"{name}: the seconds tick between {lo * 1e3:+.2f} and {hi * 1e3:+.2f} ms of the edge ({n} ticks)")
            verdict.append((max(abs(lo), abs(hi)), name, lo, hi))
    if verdict:
        verdict.sort()
        _, name, lo, hi = verdict[0]
        out.append(f"=> the seconds follow the {name} edge of SQW, {lo * 1e3:+.2f} .. {hi * 1e3:+.2f} ms after it")
    else:
        out.append("=> undecided: capture longer, or read faster")
    if pps is not None:
        p = edges(digital, pps, 1)
        pairs = []
        for f in fall:
            e = _nearest(p, f)
            if e is not None and abs(f - e) < 0.5:
                pairs.append((e, f - e))
        if len(pairs) >= 2:
            k, c = fit([a for a, _ in pairs], [d for _, d in pairs])
            out.append(f"SQW falling edge against PPS: {pairs[0][1] * 1e3:+.3f} ms at the start, "
                       f"{pairs[-1][1] * 1e3:+.3f} ms at the end; drift {-k * 1e6:+.2f} ppm "
                       f"(positive: the RTC runs fast) over {pairs[-1][0] - pairs[0][0]:.0f} s")
        elif p:
            out.append("PPS: too few edges paired with SQW")
        else:
            out.append("PPS: no rising edges on that channel")
    return out


# ---- making lines ----

LINE = re.compile(r"^(\d+) (\d+) (\S+) (\S+)((?: -?\d+)*)$")


def lines_from_bytes(data):
    """[(time_s, text, errors)] split at \\n, \\r dropped."""
    out = []
    cur, t0, errs = [], None, []
    for t, b, err in data:
        if t0 is None:
            t0 = t
        if err:
            errs.append(err)
        if b == 0x0A:
            out.append((t0, bytes(cur).decode("ascii", "replace"), errs))
            cur, t0, errs = [], None, []
        elif b != 0x0D:
            cur.append(b)
    if cur:
        out.append((t0, bytes(cur).decode("ascii", "replace") + "  (unfinished)", errs))
    return out


def pin_names(spec, digital):
    """{channel column name: label} from --pins "0=bus-irq,1=transfer"."""
    names = {}
    if not spec:
        return names
    channels = sorted({c for _, c, _ in digital})
    for part in spec.split(","):
        if "=" not in part:
            continue
        k, label = part.split("=", 1)
        k = k.strip()
        for c in channels:
            if c == k or re.search(r"(?:^|\D)" + re.escape(k) + r"$", c):
                names[c] = label.strip()
    return names


def timeline(serial, digital=(), pins=None, faults_only=False):
    """The merged report, as a list of text lines."""
    pins = pins or {}
    events = []
    gaps = 0
    last_seq = None
    for t, text, errs in lines_from_bytes(serial):
        m = LINE.match(text)
        note = ""
        if m:
            seq = int(m.group(1))
            if last_seq is not None and seq != last_seq + 1:
                missing = seq - last_seq - 1
                if missing > 0:
                    gaps += missing
                    events.append((t, 0, f"!! {missing} line(s) dropped on the board (seq {last_seq + 1}..{seq - 1})"))
                else:
                    events.append((t, 0, f"!! seq went back from {last_seq} to {seq}: the board restarted?"))
            last_seq = seq
            if faults_only and m.group(4) not in FAULTS:
                continue
        elif text:
            note = "  (not a log line)"
        if errs:
            note += "  (UART errors: " + ",".join(errs) + ")"
        events.append((t, 1, text + note))
    if not faults_only:
        for t, ch, level in digital:
            events.append((t, 2, f"pin {pins.get(ch, ch)} {'rise' if level else 'fall'}"))
    events.sort(key=lambda e: (e[0], e[1]))
    out = [f"{t:12.6f}  {text}" for t, _, text in events]
    out.append(f"-- {sum(1 for e in events if e[1] == 1)} lines, {gaps} dropped on the board")
    return out


# The "what" of faults (DBG_FAULT) in this repository, for --faults.
FAULTS = {
    "fail", "issue-timeout", "bus-err", "land-timeout",
    "xfer-fail", "irq-idle", "irq-unknown", "no-slot",
    "cfg-nak", "cfg-reject", "cfg-noanswer", "cfg-uart-busy", "ubx-crc", "rx-overflow", "silent",
    "timeout", "crc", "own-id", "bad-flags", "new-partner", "seq",
}


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--serial", help="the Async Serial analyser's CSV export")
    ap.add_argument("--digital", help="the digital channels' CSV export (the debug pins)")
    ap.add_argument("--pins", help='names for the channels, e.g. "0=bus-irq,1=transfer,2=state,3=fault"')
    ap.add_argument("--faults", action="store_true", help="only the faults (and dropped lines)")
    ap.add_argument("--rtc-edge", action="store_true", help="where an RTC's seconds tick against its SQW (see above)")
    ap.add_argument("--i2c", help="the I2C analyser's CSV export (--rtc-edge)")
    ap.add_argument("--sqw", help="the SQW channel (--rtc-edge)")
    ap.add_argument("--pps", help="the GPS PPS channel (--rtc-edge, optional)")
    ap.add_argument("--address", default="0x68", help="the RTC's 7-bit I2C address (0x68)")
    ap.add_argument("--register", default="0x00", help="its seconds register (0x00)")
    a = ap.parse_args(argv)
    if a.rtc_edge:
        if not (a.i2c and a.digital and a.sqw is not None):
            ap.error("--rtc-edge needs --i2c, --digital and --sqw")
        for line in rtc_edge_report(read_i2c(a.i2c), read_digital(a.digital), a.sqw, a.pps,
                                    int(a.address, 0), int(a.register, 0)):
            print(line)
        return 0
    if not a.serial:
        ap.error("--serial is needed (or --rtc-edge)")
    serial = read_serial(a.serial)
    digital = read_digital(a.digital) if a.digital else []
    for line in timeline(serial, digital, pin_names(a.pins, digital), a.faults):
        print(line)
    return 0


if __name__ == "__main__":
    sys.exit(main())
