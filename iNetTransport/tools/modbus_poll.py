#!/usr/bin/env python3
"""Read a Modbus TCP server's input registers once a second, reconnecting
after each failure, and print what happened: for testing a board's server
(the B-L475E-IOT01A bring-up's on port 502) while other clients load it.

Each connect prints the client's own TCP port, so it can be matched against
the board's trace ("Accepted <ip>:<port>", P?'s peer port). Reads only.

Needs pymodbus 3.x (pip install pymodbus).

    python modbus_poll.py 192.168.4.156
    python modbus_poll.py 192.168.4.156 --address 0 --count 8 --times 600
"""
import argparse
import sys
import time

try:
    from pymodbus.client import ModbusTcpClient
except ImportError:
    sys.exit("needs pymodbus 3.x: pip install pymodbus")


def local_port(client):
    sock = getattr(client, "socket", None)
    try:
        return sock.getsockname()[1] if sock is not None else None
    except OSError:
        return None


def main():
    p = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    p.add_argument("host", help="the board's address")
    p.add_argument("--port", type=int, default=502)
    p.add_argument("--address", type=int, default=10, help="first input register (default 10: the x10 readings)")
    p.add_argument("--count", type=int, default=5, help="registers a read (default 5)")
    p.add_argument("--unit", type=int, default=1, help="unit id (default 1)")
    p.add_argument("--interval", type=float, default=1.0, help="seconds between reads (default 1)")
    p.add_argument("--times", type=int, default=120, help="reads to make (default 120; 0: until Ctrl-C)")
    p.add_argument("--timeout", type=float, default=3.0, help="seconds a request may take (default 3)")
    a = p.parse_args()

    c = ModbusTcpClient(a.host, port=a.port, timeout=a.timeout)
    ok = failed = connects = 0
    i = 0
    try:
        while a.times == 0 or i < a.times:
            i += 1
            stamp = time.strftime("%H:%M:%S")
            if not c.connected:
                if not c.connect():
                    failed += 1
                    print(stamp, "connect failed")
                    time.sleep(a.interval)
                    continue
                connects += 1
                print(stamp, "connected from port", local_port(c))
            try:
                try:
                    r = c.read_input_registers(a.address, count=a.count, device_id=a.unit)
                except TypeError:   # pymodbus before 3.9 names it slave
                    r = c.read_input_registers(a.address, count=a.count, slave=a.unit)
                if r.isError():
                    failed += 1
                    print(stamp, "error answer:", r)
                else:
                    ok += 1
                    print(stamp, r.registers)
            except Exception as e:   # a crossed or closed connection: start again
                failed += 1
                print(stamp, "failed:", e)
                c.close()
            time.sleep(a.interval)
    except KeyboardInterrupt:
        pass
    finally:
        c.close()
    print(f"{ok} good reads, {failed} failed, {connects} connections")


if __name__ == "__main__":
    main()
