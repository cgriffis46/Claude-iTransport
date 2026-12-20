#!/usr/bin/env python3
"""barcode_node end to end, on this machine: still images in, JSON out
through a broker that asks for client certificates, as AWS IoT Core does.

    barcode_node_mqtt_test.py <barcode_node> <test/images>

mosquitto (2.x, its mosquitto_sub) and openssl are needed; the test is
skipped (exit 0, says so) without them. Python's standard library only.

Checks:
  - every code in the images reaches dt/<thing>/barcode once, as JSON with
    the right format and text, the node's name and boot, seq 1..n;
  - status messages: "online" while running, "offline" (QoS 1, waited for)
    when it ends, after the last read;
  - the will: a node killed with SIGKILL is reported "offline" by the
    broker, with that run's boot;
  - a broker that starts after the node: the reads wait in the outbox and
    all arrive;
  - the node refuses a broker whose certificate isn't from the CA it was
    given, one whose certificate has expired (the Pi's build checks dates),
    and one whose certificate is for another name; nothing is published;
  - the broker refuses a node whose certificate isn't from its CA;
  - with --script (test/scripts/gtin_lot.mpy) only the reads the program
    accepts reach the broker, labelled, seq without gaps.
AWS IoT Core itself is not involved: its endpoint, policies and Amazon's
CA are not tried here.
"""
import json
import os
import pwd
import shutil
import signal
import socket
import subprocess
import sys
import tempfile
import time

failures = 0
checks = 0


def check(ok, what):
    global failures, checks
    checks += 1
    print(("  ok    " if ok else "  FAIL  ") + what, flush=True)
    if not ok:
        failures += 1


def run(cmd, **kw):
    return subprocess.run(cmd, check=True, stdout=subprocess.DEVNULL, stderr=subprocess.PIPE, **kw)


def free_port():
    s = socket.socket()
    s.bind(("127.0.0.1", 0))
    p = s.getsockname()[1]
    s.close()
    return p


class Pki:
    """A CA, the broker's certificates, the node's and a subscriber's."""

    def __init__(self, d):
        self.d = d

    def p(self, name):
        return os.path.join(self.d, name)

    def ca(self, name):
        run(["openssl", "req", "-x509", "-newkey", "ec", "-pkeyopt", "ec_paramgen_curve:P-256", "-nodes",
             "-keyout", self.p(name + ".key"), "-out", self.p(name + ".crt"), "-days", "30",
             "-subj", "/CN=" + name])

    def leaf(self, name, ca, cn, san=None, rsa=False, start=None, end=None):
        key = ["-newkey", "rsa:2048"] if rsa else ["-newkey", "ec", "-pkeyopt", "ec_paramgen_curve:P-256"]
        run(["openssl", "req", "-new", *key, "-nodes", "-keyout", self.p(name + ".key"),
             "-out", self.p(name + ".csr"), "-subj", "/CN=" + cn])
        # openssl ca, so the validity dates can be set (OpenSSL 3.0's x509
        # has no -not_before).
        db = os.path.join(self.d, "db-" + name)
        os.makedirs(db)
        open(os.path.join(db, "index.txt"), "w").close()
        with open(os.path.join(db, "serial"), "w") as f:
            f.write("%016X\n" % int.from_bytes(os.urandom(7), "big"))
        ext = "basicConstraints=CA:FALSE\n"
        if san:
            ext += "subjectAltName=" + san + "\n"
        with open(os.path.join(db, "ext.cnf"), "w") as f:
            f.write(ext)
        conf = os.path.join(db, "ca.cnf")
        with open(conf, "w") as f:
            f.write("[ca]\ndefault_ca=c\n[c]\ndir=%s\ndatabase=$dir/index.txt\nserial=$dir/serial\n"
                    "new_certs_dir=$dir\ndefault_md=sha256\npolicy=p\nunique_subject=no\ncopy_extensions=none\n"
                    "[p]\ncommonName=supplied\n" % db)
        dates = ["-startdate", start, "-enddate", end] if start else ["-days", "30"]
        run(["openssl", "ca", "-batch", "-config", conf, "-cert", self.p(ca + ".crt"), "-keyfile",
             self.p(ca + ".key"), "-in", self.p(name + ".csr"), "-out", self.p(name + ".crt"), "-notext",
             "-extfile", os.path.join(db, "ext.cnf"), *dates])
        os.chmod(self.p(name + ".key"), 0o600)


class Broker:
    def __init__(self, d, port, pki, cert, ca="ca"):
        self.log = os.path.join(d, "mosquitto-%s.log" % cert)
        conf = os.path.join(d, "mosquitto-%s.conf" % cert)
        with open(conf, "w") as f:
            # As root mosquitto would switch to its own user, which can't
            # read this test's private folder: keep the user running it.
            f.write("user %s\n" % pwd.getpwuid(os.getuid()).pw_name)
            f.write("per_listener_settings false\nallow_anonymous true\npersistence false\n"
                    "log_dest file %s\nlog_type all\n"
                    "listener %d 127.0.0.1\n"
                    "cafile %s\ncertfile %s\nkeyfile %s\n"
                    "require_certificate true\nuse_identity_as_username true\n"
                    % (self.log, port, pki.p(ca + ".crt"), pki.p(cert + ".crt"), pki.p(cert + ".key")))
        self.proc = subprocess.Popen(["mosquitto", "-c", conf], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        for _ in range(100):
            try:
                socket.create_connection(("127.0.0.1", port), 0.2).close()
                return
            except OSError:
                time.sleep(0.05)
        raise RuntimeError("mosquitto didn't start: " + (open(self.log).read() if os.path.exists(self.log) else ""))

    def stop(self):
        self.proc.terminate()
        self.proc.wait(5)


class Sub:
    """mosquitto_sub on dt/#, as the PLC's side would be."""

    def __init__(self, d, port, pki, name):
        self.out = open(os.path.join(d, name + ".txt"), "w+")
        self.proc = subprocess.Popen(
            ["mosquitto_sub", "-h", "127.0.0.1", "-p", str(port), "--cafile", pki.p("ca.crt"),
             "--cert", pki.p("sub.crt"), "--key", pki.p("sub.key"), "-q", "1", "-v", "-t", "dt/#",
             "-i", "sub-" + name], stdout=self.out, stderr=subprocess.DEVNULL)
        time.sleep(0.5)

    def messages(self):
        self.out.flush()
        self.out.seek(0)
        msgs = []
        for line in self.out.read().splitlines():
            topic, _, payload = line.partition(" ")
            try:
                msgs.append((topic, json.loads(payload)))
            except ValueError:
                msgs.append((topic, payload))
        return msgs

    def stop(self):
        self.proc.terminate()
        self.proc.wait(5)


def node_cmd(node, images, port, pki, thing, ca="ca.crt", cert="node.crt", key="node.key", extra=()):
    return [node, "--images", images, "--mqtt-host", "127.0.0.1", "--mqtt-port", str(port),
            "--tls-name", "localhost", "--ca", pki.p(ca), "--cert", pki.p(cert), "--key", pki.p(key),
            "--thing", thing, "--dns", "127.0.0.1", "--status-s", "1", *extra]


def wait_for(pred, timeout):
    end = time.time() + timeout
    while time.time() < end:
        if pred():
            return True
        time.sleep(0.05)
    return pred()


def main():
    if len(sys.argv) != 3:
        print(__doc__)
        return 2
    node, images = sys.argv[1], sys.argv[2]
    for tool in ("mosquitto", "mosquitto_sub", "openssl"):
        if shutil.which(tool) is None:
            print("SKIP: %s isn't installed" % tool)
            return 0

    expected = []
    with open(os.path.join(images, "expected.txt"), encoding="utf-8") as f:
        for line in f:
            name, fmt, text = line.rstrip("\n").split("|")
            if name.endswith(".pgm") or name.endswith(".ppm"):
                expected.append((fmt, text))

    d = tempfile.mkdtemp(prefix="barcode_node_mqtt_")
    try:
        pki = Pki(d)
        pki.ca("ca")
        pki.ca("otherca")
        # The broker as AWS presents itself (an RSA certificate), the node's
        # own as AWS makes them (RSA 2048), a subscriber's.
        pki.leaf("broker", "ca", "localhost", san="DNS:localhost,IP:127.0.0.1", rsa=True)
        pki.leaf("node", "ca", "line1-bc", rsa=True)
        pki.leaf("sub", "ca", "plc-side")
        pki.leaf("rogue", "otherca", "line1-bc")
        pki.leaf("brokerother", "otherca", "localhost", san="DNS:localhost,IP:127.0.0.1")
        pki.leaf("brokerexpired", "ca", "localhost", san="DNS:localhost,IP:127.0.0.1",
                 start="20200101000000Z", end="20210101000000Z")
        pki.leaf("brokerwrongname", "ca", "elsewhere.example", san="DNS:elsewhere.example")

        port = free_port()

        print("reads and status, through a broker that wants client certificates")
        broker = Broker(d, port, pki, "broker")
        sub = Sub(d, port, pki, "run1")
        r = subprocess.run(node_cmd(node, images, port, pki, "line1-bc", extra=("--image-fps", "5")),
                           stdout=subprocess.PIPE, stderr=subprocess.PIPE, timeout=60, text=True)
        check(r.returncode == 0, "the node ends by itself after the images (status %d)" % r.returncode)
        check("MQTT connected" in r.stderr, "it says it connected")
        time.sleep(0.5)
        msgs = sub.messages()
        reads = [m for t, m in msgs if t == "dt/line1-bc/barcode"]
        status = [m for t, m in msgs if t == "dt/line1-bc/status"]
        got = sorted((m.get("format"), m.get("text")) for m in reads if isinstance(m, dict))
        check(got == sorted(expected), "every code read once, format and text right (%d of %d)" %
              (len(got), len(expected)))
        if got != sorted(expected):
            print("    got:", got)
            print("    expected:", sorted(expected))
        boots = {m.get("boot") for m in reads + status if isinstance(m, dict)}
        check(len(boots) == 1 and isinstance(next(iter(boots)), int), "one boot number in every message")
        check(all(isinstance(m, dict) and m.get("node") == "line1-bc" and m.get("v") == 1 and
                  m.get("event") == "read" for m in reads), "reads carry v 1, the node's name, event read")
        check(sorted(m["seq"] for m in reads) == list(range(1, len(expected) + 1)), "seq 1..n, none twice")
        check(all(m.get("utc", "").startswith("20") and m["utc"].endswith("Z") for m in reads), "UTC times")
        check(len(status) >= 2 and status[0].get("state") == "online", "online status first")
        check(status and status[-1].get("state") == "offline", "offline status last (QoS 1, waited for)")
        order = [t for t, m in msgs]
        check(order and order[-1] == "dt/line1-bc/status" and
              max(i for i, t in enumerate(order) if t.endswith("/barcode")) < len(order) - 1,
              "the last status comes after the last read")
        check("done: %d reads" % len(expected) in r.stderr and "%d events published, 0 waiting, 0 lost" %
              len(expected) in r.stderr, "its summary: every read published, none waiting or lost")

        print("a script chooses the reads (--script)")
        scripts = os.path.join(os.path.dirname(os.path.abspath(__file__)), "scripts")
        before = len(sub.messages())
        r = subprocess.run(node_cmd(node, images, port, pki, "line1-bc",
                                    extra=("--image-fps", "5", "--script", os.path.join(scripts, "gtin_lot.mpy"))),
                           stdout=subprocess.PIPE, stderr=subprocess.PIPE, timeout=60, text=True)
        check(r.returncode == 0, "the node ends by itself (status %d)" % r.returncode)
        time.sleep(0.5)
        msgs = sub.messages()[before:]
        reads = [m for t, m in msgs if t == "dt/line1-bc/barcode"]
        gtin_lot = sorted((f, t) for f, t in expected
                          if (t.isdigit() and 12 <= len(t) <= 14) or t.startswith("BOX-"))
        check(sorted((m.get("format"), m.get("text")) for m in reads) == gtin_lot,
              "only the reads the script accepted reach the broker (%d)" % len(reads))
        check(all(m.get("label") in ("gtin", "lot") for m in reads), "with the script's labels")
        check(sorted(m["seq"] for m in reads) == list(range(1, len(reads) + 1)), "seq 1..n, no gaps")
        # The offline status is the bare will; the online ones carry the counts
        # as of when each was made (a second apart), so the last may lag.
        st = [m for t, m in msgs if t == "dt/line1-bc/status" and m.get("state") != "offline"]
        check(st and all(m.get("script") in ("running", "ended") for m in st) and
              0 <= st[-1].get("script_accepted", -1) <= len(reads),
              "the status carries the script's state and counts")

        print("the will: killed without a goodbye")
        before = len(sub.messages())
        p = subprocess.Popen(node_cmd(node, images, port, pki, "line1-bc", extra=("--loop",)),
                             stdout=subprocess.DEVNULL, stderr=subprocess.PIPE)
        ok = wait_for(lambda: any(t.endswith("/barcode") for t, _ in sub.messages()[before:]), 20)
        check(ok, "a looping node publishes")
        msgs = sub.messages()[before:]
        boot = next((m.get("boot") for t, m in msgs if isinstance(m, dict) and "boot" in m), None)
        p.send_signal(signal.SIGKILL)
        p.wait()
        ok = wait_for(lambda: any(isinstance(m, dict) and m.get("state") == "offline" and m.get("boot") == boot
                                  for t, m in sub.messages()[before:]), 10)
        check(ok, "the broker publishes the will: offline, with that run's boot")
        sub.stop()
        broker.stop()

        print("a broker that starts late: the reads wait")
        p = subprocess.Popen(node_cmd(node, images, port, pki, "late-bc", extra=("--image-fps", "20")),
                             stdout=subprocess.DEVNULL, stderr=subprocess.PIPE, text=True)
        time.sleep(1.5)   # every image played by now, nothing connected
        broker = Broker(d, port, pki, "broker")
        sub = Sub(d, port, pki, "late")
        try:
            _, err = p.communicate(timeout=60)
        except subprocess.TimeoutExpired:
            p.kill()
            _, err = p.communicate()
        check(p.returncode == 0, "it ends once they're sent (status %d)" % p.returncode)
        time.sleep(0.5)
        reads = [m for t, m in sub.messages() if t == "dt/late-bc/barcode"]
        check(len(reads) == len(expected), "all %d reads arrive (%d)" % (len(expected), len(reads)))
        sub.stop()
        broker.stop()

        # flags: mbedTLS's certificate flags (x509.h: 0x01 expired, 0x04
        # name mismatch, 0x08 not trusted), or 0 when the broker refuses us.
        def refused(broker_cert, label, flags, node_cert="node", node_ca="ca.crt"):
            want_text = "certificate flags 0x%x)" % flags
            b = Broker(d, port, pki, broker_cert)
            s = Sub(d, port, pki, "refused-" + broker_cert + node_cert) if broker_cert == "broker" else None
            p = subprocess.Popen(node_cmd(node, images, port, pki, "line1-bc", ca=node_ca,
                                          cert=node_cert + ".crt", key=node_cert + ".key", extra=("--loop",)),
                                 stdout=subprocess.DEVNULL, stderr=subprocess.PIPE, text=True)
            time.sleep(4)
            p.send_signal(signal.SIGTERM)
            try:
                _, err = p.communicate(timeout=20)
            except subprocess.TimeoutExpired:
                p.kill()
                _, err = p.communicate()
            check(p.returncode == 0, label + ": stops cleanly on SIGTERM")
            check("MQTT connected" not in err, label + ": never connected")
            check(want_text in err, label + ": says '%s'" % want_text)
            if s is not None:
                check(not s.messages(), label + ": nothing reached the broker")
                s.stop()
            b.stop()
            return err

        print("refusals")
        refused("brokerother", "a broker from another CA", 0x08)
        refused("brokerexpired", "a broker whose certificate has expired", 0x01)
        refused("brokerwrongname", "a broker certificate for another name", 0x04)
        refused("broker", "a node certificate from another CA (the broker refuses it)", 0, node_cert="rogue")

        print("the command line")
        r = subprocess.run([node, "--thing", "a/#", "--mqtt-host", "x", "--ca", "a", "--cert", "b", "--key", "c"],
                           stdout=subprocess.DEVNULL, stderr=subprocess.PIPE, text=True)
        check(r.returncode == 2 and "--thing" in r.stderr, "a thing name with / or # is refused")
        r = subprocess.run([node, "--images", images, "--mqtt-host", "x", "--thing", "t"],
                           stdout=subprocess.DEVNULL, stderr=subprocess.PIPE, text=True)
        check(r.returncode == 2 and "--key" in r.stderr, "no certificates: refused")
    finally:
        shutil.rmtree(d, ignore_errors=True)

    print("%d passed, %d failed" % (checks - failures, failures))
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
