#!/usr/bin/env python3
"""Tests for saleae_log.py on made-up exports (no real capture yet).

    python3 tools/saleae/test_saleae_log.py
"""

import csv
import os
import sys
import tempfile
import unittest

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import saleae_log  # noqa: E402

BAUD = 921600
BYTE_S = 10 / BAUD  # 8N1


def serial_rows(text, t0=0.001, style="hex"):
    rows = []
    t = t0
    for ch in text.encode("ascii"):
        if style == "hex":
            v = f"0x{ch:02X}"
        else:
            v = {13: "\\r", 10: "\\n", 32: "' '"}.get(ch, chr(ch))
        rows.append((t, v))
        t += BYTE_S
    return rows, t


def write_csv(path, header, rows):
    with open(path, "w", newline="") as f:
        w = csv.writer(f)
        w.writerow(header)
        w.writerows(rows)


class SaleaeLogTest(unittest.TestCase):
    def setUp(self):
        self.dir = tempfile.TemporaryDirectory()

    def tearDown(self):
        self.dir.cleanup()

    def path(self, name):
        return os.path.join(self.dir.name, name)

    def test_logic2_hex(self):
        rows, _ = serial_rows("1 100 mtk3339 st 0 1\r\n2 101 mtk3339 cfg-send 314 0 0\r\n")
        write_csv(self.path("s.csv"), ["name", "type", "start_time", "duration", "data"],
                  [("Async Serial", "data", f"{t:.9f}", f"{BYTE_S:.9f}", v) for t, v in rows])
        out = saleae_log.timeline(saleae_log.read_serial(self.path("s.csv")))
        self.assertIn("1 100 mtk3339 st 0 1", out[0])
        self.assertIn("2 101 mtk3339 cfg-send 314 0 0", out[1])
        self.assertTrue(out[0].strip().startswith("0.001000"))
        self.assertEqual(out[-1], "-- 2 lines, 0 dropped on the board")

    def test_logic1_ascii_with_errors_and_gap(self):
        rows, _ = serial_rows("7 5 bus start 0\r\n9 6 bus xfer-fail 0\r\n", style="ascii")
        data = [(f"{t:.9f}", v, "", "") for t, v in rows]
        data[3] = (data[3][0], data[3][1], "", "Error")   # a framing error in the first line
        write_csv(self.path("s.csv"), ["Time [s]", "Value", "Parity Error", "Framing Error"], data)
        out = saleae_log.timeline(saleae_log.read_serial(self.path("s.csv")))
        text = "\n".join(out)
        self.assertIn("7 5 bus start 0  (UART errors: Error)", text)
        self.assertIn("!! 1 line(s) dropped on the board (seq 8..8)", text)
        self.assertIn("9 6 bus xfer-fail 0", text)
        self.assertEqual(out[-1], "-- 2 lines, 1 dropped on the board")

    def test_digital_merge_and_faults(self):
        rows, t_end = serial_rows("1 0 ssm st 0 1\r\n2 0 ssm fail 1\r\n")
        write_csv(self.path("s.csv"), ["start_time", "data"], [(f"{t:.9f}", v) for t, v in rows])
        write_csv(self.path("d.csv"), ["Time [s]", "Channel 0", "Channel 3"],
                  [("0.000000", "0", "0"), ("0.000500", "1", "0"), ("0.000600", "0", "0"),
                   (f"{t_end + 0.001:.6f}", "0", "1")])
        digital = saleae_log.read_digital(self.path("d.csv"))
        self.assertEqual(len(digital), 3)   # the first row is the start, not an edge
        pins = saleae_log.pin_names("0=bus-irq,3=fault", digital)
        out = saleae_log.timeline(saleae_log.read_serial(self.path("s.csv")), digital, pins)
        self.assertIn("pin bus-irq rise", out[0])   # 0.5 ms, before the first byte
        self.assertIn("pin bus-irq fall", out[1])
        self.assertIn("pin fault rise", out[-2])
        faults = saleae_log.timeline(saleae_log.read_serial(self.path("s.csv")), digital, pins, True)
        self.assertEqual(len(faults), 2)
        self.assertIn("2 0 ssm fail 1", faults[0])

    def test_restart_and_unfinished(self):
        rows, _ = serial_rows("5 9 a b\r\n1 0 a b\r\n2 0 a")
        write_csv(self.path("s.csv"), ["start_time", "data"], [(f"{t:.9f}", v) for t, v in rows])
        out = "\n".join(saleae_log.timeline(saleae_log.read_serial(self.path("s.csv"))))
        self.assertIn("seq went back from 5 to 1", out)
        self.assertIn("2 0 a  (unfinished)", out)

    def test_parse_byte(self):
        self.assertEqual(saleae_log.parse_byte("0x41"), 0x41)
        self.assertEqual(saleae_log.parse_byte("'A'"), 0x41)
        self.assertEqual(saleae_log.parse_byte("A"), 0x41)
        self.assertEqual(saleae_log.parse_byte("\\n"), 10)
        self.assertEqual(saleae_log.parse_byte("' '"), 32)
        self.assertIsNone(saleae_log.parse_byte(""))
        self.assertIsNone(saleae_log.parse_byte("framing"))


def rtc_capture(tick_on="falling", tick_delay=0.0003, ppm=12.0, sqw_lag=0.2371, seconds=12,
                read_every=0.02, start=0.0137, bits8=False, logic1=False):
    """A made-up capture of probe mode: SQW (falling at each second of the
    RTC, rising half way), the seconds ticking tick_delay after the chosen
    edge, a read of register 0 every read_every s, and a PPS on channel 3.
    Returns (i2c header, i2c rows, digital header, digital rows)."""
    period = 1.0 / (1 + ppm * 1e-6)
    falls = [sqw_lag + k * period for k in range(seconds + 1)]
    rises = [f + period / 2 for f in falls]
    ticks = [(f if tick_on == "falling" else r) + tick_delay for f, r in zip(falls, rises)]
    dig = [(0.0, 1, 0)]
    for t, lv in sorted([(f, 0) for f in falls] + [(r, 1) for r in rises]):
        dig.append((t, lv, None))
    for k in range(seconds + 1):
        dig.append((float(k), None, 1))
        dig.append((k + 0.1, None, 0))
    dig.sort(key=lambda r: r[0])
    sqw, pps, rows = 1, 0, [("0.000000000", "1", "0")]
    for t, s_lv, p_lv in dig[1:]:
        if s_lv is not None:
            sqw = s_lv
        if p_lv is not None:
            pps = p_lv
        rows.append((f"{t:.9f}", str(sqw), str(pps)))
    i2c, t, pid = [], start, 0
    addr_w, addr_r = ("0xD0", "0xD1") if bits8 else ("0x68", "0x68")
    while t < seconds:
        secs = 7 + sum(1 for tk in ticks if tk <= t + 0.0001)   # latched at the read's START, 100 us in
        if logic1:
            i2c.append((f"{t + 0.00003:.9f}", str(pid), addr_w, "0x00", "Write", "ACK"))
            pid += 1
            i2c.append((f"{t + 0.00013:.9f}", str(pid), addr_r, f"0x{secs // 10 * 16 + secs % 10:02X}", "Read", "NAK"))
            pid += 1
        else:
            i2c += [("I2C", "start", f"{t:.9f}", "", "", "", "", ""),
                    ("I2C", "address", f"{t + 0.00001:.9f}", "", "true", addr_w, "false", ""),
                    ("I2C", "data", f"{t + 0.00004:.9f}", "", "true", "", "", "0x00"),
                    ("I2C", "start", f"{t + 0.0001:.9f}", "", "", "", "", ""),
                    ("I2C", "address", f"{t + 0.00011:.9f}", "", "true", addr_r, "true", ""),
                    ("I2C", "data", f"{t + 0.00014:.9f}", "", "false", "", "",
                     f"0x{secs // 10 * 16 + secs % 10:02X}"),
                    ("I2C", "stop", f"{t + 0.00016:.9f}", "", "", "", "", "")]
        t += read_every * (1 + 0.1 * ((pid * 7919 + len(i2c)) % 7 - 3) / 3)   # some jitter
    if logic1:
        ih = ["Time [s]", "Packet ID", "Address", "Data", "Read/Write", "ACK/NAK"]
    else:
        ih = ["name", "type", "start_time", "duration", "ack", "address", "read", "data"]
    return ih, i2c, ["Time [s]", "Channel 0", "Channel 3"], rows


class RtcEdgeTest(unittest.TestCase):
    def setUp(self):
        self.dir = tempfile.TemporaryDirectory()

    def tearDown(self):
        self.dir.cleanup()

    def report(self, **kw):
        ih, i2c, dh, dig = rtc_capture(**kw)
        ip, dp = os.path.join(self.dir.name, "i.csv"), os.path.join(self.dir.name, "d.csv")
        write_csv(ip, ih, i2c)
        write_csv(dp, dh, dig)
        return saleae_log.rtc_edge_report(saleae_log.read_i2c(ip), saleae_log.read_digital(dp), "0", "3")

    def test_falling(self):
        out = "\n".join(self.report())
        self.assertIn("follow the falling edge", out)
        self.assertIn("rising: the", out)              # the rising edge is ruled out
        self.assertIn("not this edge", out)
        self.assertIn("drift +12.00 ppm", out)
        self.assertIn("+237.100 ms at the start", out)

    def test_rising(self):
        out = "\n".join(self.report(tick_on="rising", tick_delay=0.001))
        self.assertIn("follow the rising edge", out)
        line = [l for l in out.splitlines() if l.startswith("=>")][0]
        lo, hi = [float(x) for x in line.split(", ")[1].split(" ms")[0].split(" .. ")]
        self.assertLessEqual(lo, 1.0)
        self.assertGreaterEqual(hi, 1.0)               # the true 1 ms delay inside the bracket
        self.assertLess(hi - lo, 30)

    def test_logic1_eight_bit_addresses(self):
        out = "\n".join(self.report(logic1=True, bits8=True))
        self.assertIn("follow the falling edge", out)

    def test_cli(self):
        ih, i2c, dh, dig = rtc_capture()
        ip, dp = os.path.join(self.dir.name, "i.csv"), os.path.join(self.dir.name, "d.csv")
        write_csv(ip, ih, i2c)
        write_csv(dp, dh, dig)
        self.assertEqual(saleae_log.main(["--rtc-edge", "--i2c", ip, "--digital", dp, "--sqw", "0", "--pps", "3"]), 0)


if __name__ == "__main__":
    unittest.main()
