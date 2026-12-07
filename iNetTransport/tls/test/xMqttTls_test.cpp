// Host test for xMqttClient over TLS (Config::tls = MbedTlsClient), as it
// talks to AWS IoT Core: mutual TLS to a broker whose certificate is RSA
// under an RSA root. The MQTT thread and the W5500's driver thread run for
// real on std::threads against the FreeRTOS simulation in test/stub. The
// simulated chip hands the TCP connection to a TLS terminator (MbedTlsServer,
// asking for a client certificate, on its own thread), which hands the
// plain bytes to SimMqttBroker. Certificates: TlsClientCerts.h
// (make_tls_client_certs.sh).
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstring>
#include <deque>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>
#include "MbedTlsClient.h"
#include "MbedTlsServer.h"
#include "SimDnsServer.h"
#include "SimMqttBroker.h"
#include "SimW5500.h"
#include "TlsClientCerts.h"
#include "W5500.h"
#include "xEthernet.h"
#include "xMqttClient.h"

using namespace std::chrono;

static int g_failures = 0;
static void check(bool ok, const char* what) {
    std::printf("  %s  %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) ++g_failures;
}

static long msSince(steady_clock::time_point t0) {
    return static_cast<long>(duration_cast<milliseconds>(steady_clock::now() - t0).count());
}
static void sleepMs(int ms) { std::this_thread::sleep_for(milliseconds(ms)); }

template <typename F>
static bool eventually(F f, int ms = 4000) {
    const auto t0 = steady_clock::now();
    while (msSince(t0) < ms) {
        if (f()) return true;
        sleepMs(2);
    }
    return f();
}

static std::vector<uint8_t> bytes(const char* s) { return std::vector<uint8_t>(s, s + std::strlen(s)); }

typedef W5500::w5500<FakeW5500Spi> Chip;
static const IpAddress kBroker(192, 168, 1, 20);
static const char* const kAlpn[] = {"x-amzn-mqtt-ca", nullptr};

// The broker's end of the TLS connection.
struct Terminator : TlsIo {
    struct Settings {
        const char* chainPem = tcServerChainPem;
        const char* keyPem = tcServerKeyPem;
        const char* clientCaPem = tcDeviceCaPem;   // nullptr: no client certificate asked for
    };

    SimW5500& sim;
    SimMqttBroker& broker;
    std::unique_ptr<MbedTlsServer> server;
    std::mutex m;
    std::condition_variable cv;
    std::deque<uint8_t> in;     // from the client, still encrypted
    int sock = -1;
    uint32_t gen = 0;           // a new connection's number
    bool quit = false;
    std::atomic<int> handshakes{0}, failures{0}, closes{0};
    std::thread t;

    Terminator(SimW5500& s, SimMqttBroker& b, const Settings& st) : sim(s), broker(b) {
        MbedTlsServer::Config c;
        c.certPem = st.chainPem;
        c.keyPem = st.keyPem;
        c.clientCaPem = st.clientCaPem;
        c.sessions = 1;
        server.reset(new MbedTlsServer(c));
        if (!server->begin()) std::printf("  (server begin() failed: -0x%04X)\n", -server->error());
        t = std::thread([this] { loop(); });
    }
    ~Terminator() {
        { std::lock_guard<std::mutex> g(m); quit = true; }
        cv.notify_all();
        t.join();
    }

    void newConnection(int s) {
        std::lock_guard<std::mutex> g(m);
        in.clear();
        sock = s;
        ++gen;
        cv.notify_all();
    }
    void fromClient(const std::vector<uint8_t>& d) {
        std::lock_guard<std::mutex> g(m);
        in.insert(in.end(), d.begin(), d.end());
        cv.notify_all();
    }

    // TlsIo, on the terminator's thread.
    uint32_t myGen = 0;
    int32_t recv(uint8_t* buf, size_t len, uint32_t timeoutMs) override {
        std::unique_lock<std::mutex> g(m);
        cv.wait_for(g, milliseconds(timeoutMs), [&] { return quit || gen != myGen || !in.empty(); });
        if (quit || gen != myGen) return -1;
        size_t n = 0;
        while (n < len && !in.empty()) { buf[n++] = in.front(); in.pop_front(); }
        return static_cast<int32_t>(n);
    }
    int32_t send(const uint8_t* buf, size_t len, uint32_t) override {
        int s;
        { std::lock_guard<std::mutex> g(m); if (gen != myGen) return -1; s = sock; }
        size_t at = 0;
        // Gives up as soon as its connection is gone: the client reconnects
        // on the same simulated socket, and this connection's bytes must
        // not land in the next one (on a network, that's a new port).
        for (int tries = 0; at < len && tries < 2000; ++tries) {
            {
                std::lock_guard<std::mutex> g(m);
                if (gen != myGen) return -1;
            }
            if (sim.status(static_cast<uint8_t>(s)) != W5500::w5500_SOCK_ESTABLISHED) return -1;
            at += sim.peerSend(static_cast<uint8_t>(s), buf + at, len - at);
            if (at < len) sleepMs(1);
        }
        return at == len ? static_cast<int32_t>(len) : -1;
    }

    void loop() {
        for (;;) {
            {
                std::unique_lock<std::mutex> g(m);
                cv.wait(g, [&] { return quit || gen != myGen; });
                if (quit) return;
                myGen = gen;
            }
            iTlsSession* s = server->acquire();
            if (s == nullptr) continue;
            if (!s->handshake(*this, 5000)) {
                ++failures;
                server->release(s);
                continue;
            }
            ++handshakes;
            uint8_t buf[512];
            for (;;) {
                const int32_t n = s->read(buf, sizeof buf, 5);
                if (n < 0) { ++closes; break; }
                if (n > 0) broker.feed(buf, static_cast<size_t>(n));
                const std::vector<uint8_t> out = broker.take();
                if (!out.empty() && s->write(out.data(), out.size(), 1000) < 0) break;
                std::lock_guard<std::mutex> g(m);
                if (quit || gen != myGen) break;
            }
            server->release(s);
        }
    }
};

// A W5500 behind an xEthernet with its driver thread, the terminator and
// broker behind the chip, and an xMqttClient over an MbedTlsClient.
struct Rig {
    SimMqttBroker broker;
    SimDnsServer dnsSrv;
    std::atomic<int> sock{-1};
    std::atomic<int> tcpConnects{0};
    std::unique_ptr<SimW5500> sim{new SimW5500};
    std::unique_ptr<Terminator> term;
    std::unique_ptr<Chip> chip;
    std::unique_ptr<xEthernet> eth;
    std::unique_ptr<MbedTlsClient> tls;
    std::unique_ptr<xMqttClient> mqtt;
    std::atomic<bool> quit{false};
    std::thread driver, mqttThread;
    bool started = false;
    bool tlsReady = false;

    static MbedTlsClient::Config tlsDefaults() {
        MbedTlsClient::Config t;
        t.caPem = tcRootCaPem;
        t.serverName = "abc123-ats.broker.test";   // as an AWS endpoint: a name under the certificate's wildcard
        t.certPem = tcClientEcCertPem;
        t.keyPem = tcClientEcKeyPem;
        return t;
    }
    static xMqttClient::Config defaults() {
        xMqttClient::Config c;
        c.host = "abc123-ats.broker.test";
        c.port = 8883;
        c.session.clientId = "thing-ec";
        c.reconnectMinMs = 100;
        c.reconnectMaxMs = 400;
        c.tlsHandshakeMs = 3000;
        c.inFlightBytes = 4096;   // 1 KB a QoS 1 slot: the 900 byte message below
        return c;
    }

    explicit Rig(MbedTlsClient::Config t = tlsDefaults(), xMqttClient::Config cfg = defaults(),
                 Terminator::Settings st = Terminator::Settings()) {
        term.reset(new Terminator(*sim, broker, st));
        chip.reset(new Chip(W5500::w5500_param_t(), *sim));
        eth.reset(new xEthernet(*chip));
        NetConfig net;
        net.mac = MacAddress(0x02, 0, 0, 0x12, 0x34, 0x56);
        net.ip = IpAddress(192, 168, 1, 50);
        net.subnet = IpAddress(255, 255, 255, 0);
        net.gateway = IpAddress(192, 168, 1, 1);
        net.dhcp = false;
        net.dns = dnsSrv.server;
        dnsSrv.a["abc123-ats.broker.test"] = kBroker;
        sim->onUdpSend = [this](uint8_t s, IpAddress dst, uint16_t port, std::vector<uint8_t> data) {
            if (port != 53 || dst != dnsSrv.server) return;
            const std::vector<uint8_t> reply = dnsSrv.handle(data.data(), data.size());
            if (!reply.empty()) sim->peerSendUdp(s, dst, port, reply.data(), reply.size());
        };
        sim->onTcpConnect = [this](uint8_t s, IpAddress dst, uint16_t port) {
            if (dst != kBroker || port != 8883) return;
            broker.newConnection();
            sock = s;
            ++tcpConnects;
            term->newConnection(s);
        };
        sim->onTcpSend = [this](uint8_t s, std::vector<uint8_t> data) {
            if (s != sock) return;
            term->fromClient(data);
        };
        eth->begin(net);
        driver = std::thread([this] { while (!quit) eth->service(20); });
        tls.reset(new MbedTlsClient(t));
        tlsReady = tls->begin();
        cfg.tls = tls.get();
        mqtt.reset(new xMqttClient(*eth, cfg));
    }

    bool start() {
        if (!mqtt->begin()) return false;
        mqttThread = std::thread([this] { mqtt->run(); });
        started = true;
        return true;
    }

    bool deliver(const char* topic, const std::vector<uint8_t>& payload, uint8_t qos) {
        return broker.deliver(topic, payload, qos);   // the terminator takes it from the broker
    }
    void drop() { const int s = sock; if (s >= 0) sim->peerClose(static_cast<uint8_t>(s)); }

    template <typename F>
    auto b(F f) -> decltype(f(broker)) { return broker.with(f); }

    void stopMqtt() {
        if (!started) return;
        mqtt->stop();
        mqttThread.join();
        started = false;
    }

    ~Rig() {
        stopMqtt();
        mqtt.reset();
        quit = true;
        driver.join();
        term.reset();
    }
};

static int connects(Rig& r) { return r.b([](SimMqttBroker& k) { return k.connects; }); }

int main() {
    std::printf("MbedTlsClient::begin()\n");
    {
        MbedTlsClient::Config t = Rig::tlsDefaults();
        t.caPem = nullptr;
        MbedTlsClient a(t);
        check(!a.begin(), "refuses no authority to check the server against");
        t = Rig::tlsDefaults();
        t.serverName = "";
        MbedTlsClient b(t);
        check(!b.begin(), "refuses no server name");
        t = Rig::tlsDefaults();
        t.keyPem = nullptr;
        MbedTlsClient c(t);
        check(!c.begin(), "refuses a certificate without its key");
        t = Rig::tlsDefaults();
        t.keyPem = "-----BEGIN PRIVATE KEY-----\nnot a key\n-----END PRIVATE KEY-----\n";
        MbedTlsClient d(t);
        check(!d.begin() && d.error() != 0, "refuses a key it can't parse, with mbedTLS's code");
        t = Rig::tlsDefaults();
        t.certPem = t.keyPem = nullptr;
        MbedTlsClient e(t);
        check(e.begin(), "takes no client certificate at all (server-only TLS)");
        MbedTlsClient f(Rig::tlsDefaults());
        check(f.begin(), "takes the EC client");
        t = Rig::tlsDefaults();
        t.certPem = tcClientRsaCertPem;
        t.keyPem = tcClientRsaKeyPem;
        MbedTlsClient g(t);
        check(g.begin(), "and the RSA one (PKCS#1 key, as the AWS console makes them)");
        t.alpn = kAlpn;
        MbedTlsClient h(t);
        check(h.begin(), "with ALPN");
        uint8_t x[4];
        check(f.read(x, sizeof x, 0) == -1 && f.write(x, sizeof x, 0) == -1 && f.pending() == 0,
              "read()/write() before a handshake: -1");
    }

    std::printf("connect over mutual TLS, subscribe, publish, receive\n");
    {
        Rig r;
        check(r.tlsReady, "the client's TLS set up");
        check(r.start(), "begin()");
        const auto t0 = steady_clock::now();
        check(r.mqtt->waitConnected(8000), "connects: DNS, TCP to 8883, the handshake, CONNECT/CONNACK");
        std::printf("  (connected in %ld ms)\n", msSince(t0));
        check(r.term->handshakes == 1 && r.tls->handshakes() == 1, "one handshake, both ends");
        check(r.b([](SimMqttBroker& k) { return k.clientId == "thing-ec"; }), "CONNECT reached the broker through TLS");

        check(r.mqtt->subscribe("$aws/things/thing-ec/shadow/update/accepted", 1), "subscribe() is granted");
        check(r.mqtt->publish("dt/thing-ec/temp", "21.5"), "QoS 0 publish");
        check(r.mqtt->publish("dt/thing-ec/temp", "22.0", 1), "QoS 1 publish, acknowledged");
        auto pub = r.broker.publishedCopy();
        check(pub.size() == 2 && pub[0].payload == bytes("21.5") && pub[1].payload == bytes("22.0") && pub[1].qos == 1,
              "both reach the broker, in order");

        uint8_t buf[1100];
        MqttMessage m;
        r.deliver("$aws/things/thing-ec/shadow/update/accepted", bytes("{\"state\":{}}"), 1);
        check(r.mqtt->receive(buf, sizeof buf, m, 3000) && m.len == 12 &&
                  std::strcmp(m.topic, "$aws/things/thing-ec/shadow/update/accepted") == 0,
              "receives a message through TLS");
        check(eventually([&] { return r.b([](SimMqttBroker& k) { return k.pubacks.size() == 1; }); }),
              "and acknowledges it");

        // A message bigger than a read of the MQTT thread (256 bytes) and
        // than one TLS read: several reads from one record, pending() > 0.
        std::vector<uint8_t> big(900);
        for (size_t i = 0; i < big.size(); ++i) big[i] = static_cast<uint8_t>(i * 7 + 1);
        r.deliver("$aws/things/thing-ec/shadow/update/accepted", big, 0);
        check(r.mqtt->receive(buf, sizeof buf, m, 3000) && m.len == big.size() &&
                  std::memcmp(m.payload, big.data(), big.size()) == 0,
              "a 900 byte message whole");
        check(r.mqtt->publish("dt/thing-ec/blob", big.data(), big.size(), 1), "and one sent");
        pub = r.broker.publishedCopy();
        check(!pub.empty() && pub.back().payload == big, "arrives whole");

        // Publishers on another thread while messages come in: the TLS
        // session must never be read and written at the same time.
        check(r.mqtt->subscribe("cmd/#", 0), "another subscription");
        std::atomic<int> sent{0};
        std::thread pubT([&] {
            char t[32];
            for (int i = 0; i < 200; ++i) {
                std::snprintf(t, sizeof t, "%d", i);
                if (r.mqtt->publish("dt/thing-ec/seq", t, i % 4 == 0 ? 1 : 0)) ++sent;
            }
        });
        int got = 0;
        for (int i = 0; i < 60; ++i) {
            char t[16];
            std::snprintf(t, sizeof t, "m%d", i);
            r.deliver("cmd/x", bytes(t), 0);
            sleepMs(1);
        }
        while (got < 60 && r.mqtt->receive(buf, sizeof buf, m, 2000)) ++got;
        pubT.join();
        check(sent == 200, "200 publishes from another thread");
        check(got == 60, "while 60 messages came in");
        check(eventually([&] {
                  int n = 0, last = -1;
                  bool ordered = true;
                  for (auto& p : r.broker.publishedCopy()) {
                      if (p.topic != "dt/thing-ec/seq") continue;
                      const int v = std::atoi(std::string(p.payload.begin(), p.payload.end()).c_str());
                      if (v != last + 1) ordered = false;
                      last = v;
                      ++n;
                  }
                  return n == 200 && ordered;
              }),
              "all 200 at the broker, in order");
        check(!r.broker.with([](SimMqttBroker& k) { return k.protocolError; }), "the broker saw no garbage");
        check(r.term->closes == 0 && r.mqtt->stats().disconnects == 0, "and the connection held");

        r.stopMqtt();
        check(r.b([](SimMqttBroker& k) { return k.disconnects == 1; }), "stop() says DISCONNECT through TLS");
        check(eventually([&] { return r.term->closes == 1; }), "and the server sees the session end");
    }

    std::printf("the RSA client key and ALPN\n");
    {
        MbedTlsClient::Config t = Rig::tlsDefaults();
        t.certPem = tcClientRsaCertPem;
        t.keyPem = tcClientRsaKeyPem;
        t.alpn = kAlpn;
        xMqttClient::Config c = Rig::defaults();
        c.session.clientId = "thing-rsa";
        Rig r(t, c);
        r.start();
        check(r.mqtt->waitConnected(8000), "connects with an RSA 2048 client key");
        check(r.tls->alpn() == nullptr, "a server without ALPN chose none (the client carries on)");
        check(r.mqtt->publish("dt/thing-rsa/t", "1", 1), "and publishes");
    }

    std::printf("reconnect: a new handshake each time\n");
    {
        Rig r;
        r.start();
        check(r.mqtt->waitConnected(8000), "connected");
        check(r.mqtt->subscribe("cmd/#", 1), "subscribed");
        r.b([](SimMqttBroker& k) { k.ackPublishes = false; return 0; });
        check(!r.mqtt->publish("log", "unacked", 1, false, 200), "a QoS 1 publish left unacknowledged");
        r.b([](SimMqttBroker& k) { k.ackPublishes = true; return 0; });
        r.drop();
        check(eventually([&] { return connects(r) == 2 && r.mqtt->connected(); }, 8000), "reconnects");
        check(r.term->handshakes == 2 && r.tls->handshakes() == 2, "with a second handshake");
        check(eventually([&] { return r.broker.subCount() == 1; }), "re-subscribes");
        check(eventually([&] {
                  auto p = r.broker.publishedCopy();
                  return p.size() == 2 && p[1].topic == "log" && p[1].dup;
              }),
              "re-sends the unacknowledged message");
        uint8_t buf[1100];
        MqttMessage m;
        r.deliver("cmd/a", bytes("x"), 1);
        check(r.mqtt->receive(buf, sizeof buf, m, 3000) && std::strcmp(m.topic, "cmd/a") == 0, "receives after it");
        check(r.mqtt->stats().tlsFailures == 0, "no handshake failed");
    }

    std::printf("refused: never optimistically connected\n");
    {
        // The server's certificate from a root the client doesn't trust.
        Terminator::Settings st;
        st.chainPem = tcOtherServerChainPem;
        Rig r(Rig::tlsDefaults(), Rig::defaults(), st);
        r.start();
        check(eventually([&] { return r.mqtt->stats().tlsFailures >= 2; }, 8000), "an untrusted server: refused, retried");
        r.stopMqtt();   // the session is the MQTT thread's while it runs
        check((r.tls->verifyFlags() & MBEDTLS_X509_BADCERT_NOT_TRUSTED) != 0, "verifyFlags(): not trusted");
        check(connects(r) == 0 && !r.mqtt->connected(), "nothing reached the broker");
        check(r.tcpConnects >= 2, "each try a new TCP connection");
    }
    {
        MbedTlsClient::Config t = Rig::tlsDefaults();
        t.serverName = "abc123-ats.elsewhere.test";
        xMqttClient::Config c = Rig::defaults();
        Rig r(t, c);
        r.dnsSrv.a["abc123-ats.elsewhere.test"] = kBroker;
        r.start();
        check(eventually([&] { return r.mqtt->stats().tlsFailures >= 1; }, 8000), "a certificate for another name: refused");
        r.stopMqtt();
        check((r.tls->verifyFlags() & MBEDTLS_X509_BADCERT_CN_MISMATCH) != 0, "verifyFlags(): the name");
        check(connects(r) == 0, "nothing reached the broker");
    }
    {
        MbedTlsClient::Config t = Rig::tlsDefaults();
        t.certPem = t.keyPem = nullptr;
        Rig r(t);
        r.start();
        check(eventually([&] { return r.mqtt->stats().tlsFailures >= 1 && r.term->failures >= 1; }, 8000),
              "no client certificate where the broker asks for one: refused");
        check(connects(r) == 0, "nothing reached the broker");
    }
    {
        MbedTlsClient::Config t = Rig::tlsDefaults();
        t.certPem = tcStrangerCertPem;   // the same key, an authority the broker doesn't know
        Rig r(t);
        r.start();
        check(eventually([&] { return r.term->failures >= 1 && r.mqtt->stats().tlsFailures >= 1; }, 8000),
              "a client certificate from an unknown authority: refused by the broker");
        check(connects(r) == 0, "nothing reached the broker");
    }
    {
        // A server that isn't speaking TLS at all: it answers with plain MQTT.
        xMqttClient::Config c = Rig::defaults();
        c.tlsHandshakeMs = 300;
        Rig r(Rig::tlsDefaults(), c);
        r.sim->onTcpSend = [&r](uint8_t s, std::vector<uint8_t>) {
            static const uint8_t junk[] = {0x20, 0x02, 0x00, 0x00};
            r.sim->peerSend(s, junk, sizeof junk);
        };
        r.start();
        check(eventually([&] { return r.mqtt->stats().tlsFailures >= 1; }, 8000), "a plain-TCP server: refused");
        check(!r.mqtt->connected(), "not connected");
    }

    std::printf("%s\n", g_failures ? "FAILED" : "all passed");
    return g_failures ? 1 : 0;
}
