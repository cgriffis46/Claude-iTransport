#!/usr/bin/env python3
"""Several web clients at once against a board's HMI server, to make a
freeze happen while you watch.

    python3 web_load.py 192.168.4.156                     # 2 clients, as a phone and a PC
    python3 web_load.py 192.168.4.156 --clients 4 --interval 0.5 --csv run.csv
    python3 web_load.py 192.168.4.156 --duration 3600 --report 60
    python3 web_load.py --self-test                       # against a local stand-in

Each client does what the HMI page does in Live mode: GET
/api/tags?names=<every tag> every --interval seconds (+-20 %, so clients
drift against each other), one request a connection, given up after
--timeout s. Every --page-every requests it loads the page as a browser
reload does (/ then /hmi.html, gzip accepted). With --burst N a client now
and then opens N connections at once, as a browser does when a page loads.

Every --report seconds a line: requests answered and failed (by kind:
refused, connect timeout, read timeout, reset, closed early, HTTP status,
bad JSON), latency p50/p95/max, and the board's own figures from the
answer (web.requests, web.errors, sys.heap_min, wifi.lost when the tags are
there). When nothing has answered for --down-after s, it prints "DOWN" with
the time of the last answer and keeps asking; when answers come back,
"BACK" and how long it was out. Ping the board meanwhile: the module
answers ping by itself, so ping alone doesn't show the web server is up.

Exit status: 0 no outage, 1 an outage (or --stop-on-down), 2 usage.
Python 3 standard library only; no proxy is used.
"""
import argparse
import csv
import gzip
import http.client
import json
import random
import socket
import statistics
import sys
import threading
import time

# The bring-up's tags (hmi/bringup.json's samples), in the page's order.
DEFAULT_TAGS = (
    "sys.days,sys.time,sys.heap,sys.heap_min,flash.boots,flash.ok,flash.used_kb,"
    "flash.ops,flash.fails,wifi.link,wifi.rssi,wifi.joins,wifi.lost,wifi.rx_kb,"
    "wifi.tx_kb,web.requests,web.errors,web.active,echo.conns,env.t_c,env.rh_pct,"
    "env.p_hpa,env.lps_t_c,env.hts_ok,env.lps_ok,time.known,time.utc,log.on,"
    "log.records,log.waiting,log.failures,log.free_kb")
SHOWN = ("web.requests", "web.errors", "sys.heap_min", "wifi.lost")
BROWSER = {"User-Agent": "Mozilla/5.0 (web_load.py)", "Accept": "*/*",
           "Accept-Encoding": "gzip, deflate", "Connection": "close"}


def stamp(t=None):
    return time.strftime("%H:%M:%S", time.localtime(time.time() if t is None else t))


class Stats:
    """Shared by the clients: counts since the last report, and the board's figures."""

    def __init__(self):
        self.lock = threading.Lock()
        self.ok = 0
        self.fails = {}
        self.lat = []
        self.board = {}
        self.total_ok = 0
        self.total_fail = 0
        self.last_ok = time.time()
        self.down_since = None      # time of the last answer when DOWN was declared
        self.outages = []           # (last answer, back) pairs

    def good(self, ms, values):
        with self.lock:
            self.ok += 1
            self.total_ok += 1
            self.lat.append(ms)
            self.last_ok = time.time()
            for k in SHOWN:
                if values.get(k) is not None:
                    self.board[k] = values[k]
            if self.down_since is not None:
                out = self.last_ok - self.down_since
                print(f"{stamp()} BACK after {out:.1f} s without an answer", flush=True)
                self.outages.append((self.down_since, self.last_ok))
                self.down_since = None

    def bad(self, kind):
        with self.lock:
            self.fails[kind] = self.fails.get(kind, 0) + 1
            self.total_fail += 1

    def take(self):
        with self.lock:
            r = (self.ok, dict(self.fails), list(self.lat), dict(self.board))
            self.ok, self.fails, self.lat = 0, {}, []
            return r


def request(host, port, path, timeout, headers):
    """One GET on its own connection: (kind, ms, status, body). kind None is an answer."""
    t0 = time.monotonic()
    c = http.client.HTTPConnection(host, port, timeout=timeout)
    phase = "connect"
    try:
        c.connect()
        phase = "read"
        c.request("GET", path, headers=headers)
        r = c.getresponse()
        body = r.read()
        if r.getheader("Content-Encoding", "") == "gzip":
            body = gzip.decompress(body)
        return None, (time.monotonic() - t0) * 1000.0, r.status, body
    except ConnectionRefusedError:
        kind = "refused"
    except (socket.timeout, TimeoutError):
        kind = "connect-timeout" if phase == "connect" else "read-timeout"
    except ConnectionResetError:
        kind = "reset"
    except (http.client.RemoteDisconnected, http.client.IncompleteRead, BrokenPipeError):
        kind = "closed-early"
    except (OSError, http.client.HTTPException) as e:
        kind = type(e).__name__
    finally:
        c.close()
    return kind, (time.monotonic() - t0) * 1000.0, 0, b""


def tags_values(body):
    """{name: value} from {"tags":[...]}, or None if it isn't that."""
    try:
        d = json.loads(body)
        return {t["name"]: t.get("value") for t in d["tags"]}
    except (ValueError, KeyError, TypeError):
        return None


def client(n, args, stats, stop, writer, wlock):
    path = "/api/tags?names=" + args.tags
    rng = random.Random(n)
    done = 0
    stop.wait(rng.uniform(0, args.interval))       # clients don't start in step

    def log(what, kind, ms, status):
        if writer:
            with wlock:
                writer.writerow([f"{time.time():.3f}", n, what, kind or "ok", status, f"{ms:.1f}"])

    def burst_one():
        kind, ms, status, _ = request(args.host, args.port, "/api/tags?names=sys.heap",
                                      args.timeout, BROWSER)
        if kind is None and status == 200:
            stats.good(ms, {})
        else:
            stats.bad(kind or f"http-{status}")
        return kind, ms, status

    while not stop.is_set():
        due = time.monotonic() + args.interval * rng.uniform(0.8, 1.2)
        done += 1
        if args.burst and rng.random() < args.burst_chance:
            threads = [threading.Thread(target=lambda: log("burst", *burst_one()), daemon=True)
                       for _ in range(args.burst)]
            for t in threads:
                t.start()
            for t in threads:
                t.join()
        if args.page_every and done % args.page_every == 0:
            for p in ("/", "/hmi.html"):
                kind, ms, status, _ = request(args.host, args.port, p, args.timeout, BROWSER)
                ok = kind is None and status in (200, 302, 304)
                if ok:
                    stats.good(ms, {})
                else:
                    stats.bad(kind or f"http-{status}")
                log(p, kind, ms, status)
        kind, ms, status, body = request(args.host, args.port, path, args.timeout, BROWSER)
        if kind is None and status != 200:
            kind = f"http-{status}"
        values = tags_values(body) if kind is None else None
        if kind is None and values is None:
            kind = "bad-json"
        if kind is None:
            stats.good(ms, values)
        else:
            stats.bad(kind)
        log("tags", kind, ms, status)
        stop.wait(max(0.0, due - time.monotonic()))


def report(stats, args, started):
    ok, fails, lat, board = stats.take()
    up = time.time() - started
    parts = [f"{stamp()} +{up:7.0f}s ok {ok:4d}"]
    nfail = sum(fails.values())
    parts.append(f"fail {nfail:3d}" + (" (" + ", ".join(f"{k} {v}" for k, v in sorted(fails.items())) + ")"
                                       if fails else ""))
    if lat:
        lat.sort()
        p95 = lat[min(len(lat) - 1, int(len(lat) * 0.95))]
        parts.append(f"ms p50 {statistics.median(lat):.0f} p95 {p95:.0f} max {lat[-1]:.0f}")
    if board:
        parts.append("board " + " ".join(f"{k}={board[k]:g}" if isinstance(board[k], (int, float))
                                         else f"{k}={board[k]}" for k in SHOWN if k in board))
    print("  ".join(parts), flush=True)


def run(args):
    stats = Stats()
    stop = threading.Event()
    writer, f, wlock = None, None, threading.Lock()
    if args.csv:
        f = open(args.csv, "w", newline="")
        writer = csv.writer(f)
        writer.writerow(["time", "client", "what", "result", "status", "ms"])
    started = time.time()
    print(f"{stamp()} {args.clients} clients on {args.host}:{args.port}, every {args.interval} s"
          f" (+-20 %), timeout {args.timeout} s; DOWN after {args.down_after} s without an answer",
          flush=True)
    threads = [threading.Thread(target=client, args=(i, args, stats, stop, writer, wlock), daemon=True)
               for i in range(args.clients)]
    for t in threads:
        t.start()
    next_report = time.time() + args.report
    code = 0
    try:
        while True:
            time.sleep(0.2)
            now = time.time()
            with stats.lock:
                if stats.down_since is None and now - stats.last_ok > args.down_after:
                    stats.down_since = stats.last_ok
                    print(f"{stamp()} DOWN: no answer since {stamp(stats.last_ok)}"
                          f" ({now - stats.last_ok:.0f} s)", flush=True)
                    if args.stop_on_down:
                        code = 1
                        break
            if now >= next_report:
                report(stats, args, started)
                next_report += args.report
            if args.duration and now - started >= args.duration:
                break
    except KeyboardInterrupt:
        print()
    stop.set()
    for t in threads:
        t.join(args.timeout * 3 + 1)
    report(stats, args, started)
    with stats.lock:
        still = stats.down_since
        outs = list(stats.outages)
        print(f"{stamp()} done: {stats.total_ok} answered, {stats.total_fail} failed, "
              f"{len(outs)} outage(s)" + (" and still DOWN" if still is not None else ""), flush=True)
        for a, b in outs:
            print(f"  out {stamp(a)} .. {stamp(b)} ({b - a:.1f} s)")
        if outs or still is not None:
            code = 1
    if f:
        f.close()
    return code


# --- self test: a stand-in board that can stop answering -----------------------------

def self_test():
    import http.server

    state = {"frozen_until": 0.0, "requests": 0, "max_at_once": 0, "at_once": 0}
    lock = threading.Lock()

    class H(http.server.BaseHTTPRequestHandler):
        def log_message(self, *a):
            pass

        def do_GET(self):
            with lock:
                state["at_once"] += 1
                state["max_at_once"] = max(state["max_at_once"], state["at_once"])
            try:
                while time.time() < state["frozen_until"]:   # a frozen module: no answer at all
                    time.sleep(0.05)
                with lock:
                    state["requests"] += 1
                if self.path == "/":
                    self.send_response(302)
                    self.send_header("Location", "/hmi.html#live")
                    self.send_header("Content-Length", "0")
                    self.end_headers()
                    return
                if self.path == "/hmi.html":
                    body = gzip.compress(b"<html>" + b"x" * 30000 + b"</html>")
                    self.send_response(200)
                    self.send_header("Content-Encoding", "gzip")
                elif self.path.startswith("/api/tags?names="):
                    names = self.path.split("=", 1)[1].split(",")
                    tags = [{"name": n, "value": state["requests"] if n == "web.requests" else 1}
                            for n in names]
                    body = json.dumps({"tags": tags}).encode()
                    self.send_response(200)
                else:
                    body = b"no"
                    self.send_response(404)
                self.send_header("Content-Length", str(len(body)))
                self.end_headers()
                self.wfile.write(body)
            finally:
                with lock:
                    state["at_once"] -= 1

    class Server(http.server.ThreadingHTTPServer):
        def handle_error(self, request, client_address):
            pass                    # a client that gave up mid-answer: expected here

    srv = Server(("127.0.0.1", 0), H)
    srv.daemon_threads = True
    port = srv.server_address[1]
    threading.Thread(target=srv.serve_forever, daemon=True).start()

    def args_for(**kw):
        a = argparse.Namespace(host="127.0.0.1", port=port, clients=3, interval=0.1, timeout=0.5,
                               duration=4.0, report=1.0, down_after=0.8, stop_on_down=False,
                               page_every=5, burst=3, burst_chance=0.3, tags=DEFAULT_TAGS, csv=None)
        for k, v in kw.items():
            setattr(a, k, v)
        return a

    failures = []

    def check(cond, what):
        print(("  ok    " if cond else "  FAIL  ") + what, flush=True)
        if not cond:
            failures.append(what)

    print("-- healthy board")
    code = run(args_for())
    check(code == 0, "no outage: exit 0")
    check(state["requests"] > 40, f"requests answered ({state['requests']})")
    check(state["max_at_once"] >= 2, f"connections overlapped ({state['max_at_once']} at once)")

    print("-- a board that stops answering for 2 s, then comes back")
    t = threading.Timer(1.0, lambda: state.update(frozen_until=time.time() + 2.0))
    t.start()
    code = run(args_for(duration=5.0))
    check(code == 1, "the outage is reported: exit 1")

    print("-- a board that stops for good, --stop-on-down")
    state["frozen_until"] = time.time() + 30
    t0 = time.time()
    code = run(args_for(duration=20.0, stop_on_down=True))
    check(code == 1 and time.time() - t0 < 5, "stops soon after DOWN")
    state["frozen_until"] = 0
    srv.shutdown()

    print("-- a port nobody listens on")
    s = socket.socket()
    s.bind(("127.0.0.1", 0))
    dead = s.getsockname()[1]
    s.close()
    code = run(args_for(port=dead, duration=1.5, down_after=0.5, page_every=0, burst=0))
    check(code == 1, "refused connections count as an outage")

    print("self test: " + ("passed" if not failures else f"{len(failures)} failed"))
    return 0 if not failures else 1


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("host", nargs="?", help="the board's address")
    p.add_argument("--port", type=int, default=80)
    p.add_argument("--clients", type=int, default=2, help="clients at once (default 2: a phone and a PC)")
    p.add_argument("--interval", type=float, default=1.0,
                   help="seconds between a client's requests, +-20 %% (default 1, the page's refreshMs)")
    p.add_argument("--timeout", type=float, default=4.0, help="seconds before a request is given up (default 4, as the page)")
    p.add_argument("--duration", type=float, default=0, help="seconds to run (default 0: until Ctrl-C)")
    p.add_argument("--report", type=float, default=10.0, help="seconds between report lines (default 10)")
    p.add_argument("--down-after", type=float, default=10.0,
                   help="seconds without any answer before DOWN is declared (default 10)")
    p.add_argument("--stop-on-down", action="store_true", help="stop at the first DOWN")
    p.add_argument("--page-every", type=int, default=60,
                   help="load / and /hmi.html every N requests of a client (default 60; 0 never)")
    p.add_argument("--burst", type=int, default=0,
                   help="now and then open this many connections at once (default 0: off)")
    p.add_argument("--burst-chance", type=float, default=0.05, help="chance of a burst a request (default 0.05)")
    p.add_argument("--tags", default=DEFAULT_TAGS, help="comma-separated tag names (default: the bring-up's 32)")
    p.add_argument("--csv", help="write every request to this CSV file")
    p.add_argument("--self-test", action="store_true", help="run against a local stand-in, to check the script")
    args = p.parse_args()
    if args.self_test:
        sys.exit(self_test())
    if not args.host:
        p.error("give the board's address (or --self-test)")
    if args.clients < 1 or args.interval <= 0 or args.timeout <= 0:
        p.error("--clients, --interval and --timeout must be positive")
    sys.exit(run(args))


if __name__ == "__main__":
    main()
