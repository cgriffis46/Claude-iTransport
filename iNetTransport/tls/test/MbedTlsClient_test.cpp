// MbedTlsClient against OpenSSL's own server (openssl s_server, over the
// loopback), so the client is checked against a TLS stack other than
// mbedTLS: AWS-shaped certificates (an RSA server chain, client
// certificates with EC and RSA keys, ALPN "x-amzn-mqtt-ca"), and the
// refusals (an untrusted server, the wrong name, no or a stranger's client
// certificate). Needs openssl on PATH and Linux's /proc/net/tcp; certificates from TlsClientCerts.h.
#include <arpa/inet.h>
#include <netinet/in.h>
#include <poll.h>
#include <signal.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <unistd.h>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <thread>
#include "MbedTlsClient.h"
#include "TlsClientCerts.h"
#include "mbedtls/platform.h"

// mbedTLS's heap, counted: what a connection takes at its peak, and that
// close() gives it all back. (On a 64-bit PC: pointers and size_t are
// twice an MCU's, so these are upper bounds for a Cortex-M.)
static size_t g_heapNow = 0, g_heapPeak = 0;
static void* countCalloc(size_t n, size_t size) {
    if (size && n > static_cast<size_t>(-1) / size) return nullptr;
    const size_t bytes = n * size;
    size_t* p = static_cast<size_t*>(std::calloc(1, bytes + sizeof(size_t) * 2));
    if (p == nullptr) return nullptr;
    p[0] = bytes;
    g_heapNow += bytes;
    if (g_heapNow > g_heapPeak) g_heapPeak = g_heapNow;
    return p + 2;
}
static void countFree(void* q) {
    if (q == nullptr) return;
    size_t* p = static_cast<size_t*>(q) - 2;
    g_heapNow -= p[0];
    std::free(p);
}

static int g_failures = 0;
static void check(bool ok, const char* what) {
    std::printf("  %s  %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) ++g_failures;
}

static std::string g_dir;
static std::string writeFile(const char* name, const char* text) {
    const std::string path = g_dir + "/" + name;
    FILE* f = std::fopen(path.c_str(), "w");
    std::fputs(text, f);
    std::fclose(f);
    return path;
}

// A TlsIo over a connected socket.
struct SockIo : TlsIo {
    int fd = -1;
    int32_t recv(uint8_t* buf, size_t len, uint32_t timeoutMs) override {
        pollfd p{fd, POLLIN, 0};
        const int r = ::poll(&p, 1, static_cast<int>(timeoutMs));
        if (r == 0) return 0;
        if (r < 0) return -1;
        const ssize_t n = ::recv(fd, buf, len, 0);
        return n > 0 ? static_cast<int32_t>(n) : -1;
    }
    int32_t send(const uint8_t* buf, size_t len, uint32_t) override {
        const ssize_t n = ::send(fd, buf, len, MSG_NOSIGNAL);
        return n > 0 ? static_cast<int32_t>(n) : -1;
    }
};

static int g_port = 0;

// Whether something listens on 127.0.0.1:port, from /proc/net/tcp
// (local address and port in hex, state 0A = LISTEN).
static bool listening(int port) {
    FILE* f = std::fopen("/proc/net/tcp", "r");
    if (f == nullptr) return false;
    char line[256];
    bool found = false;
    char want[16];
    std::snprintf(want, sizeof want, ":%04X ", port);
    while (!found && std::fgets(line, sizeof line, f)) {
        if (std::strstr(line, want) != nullptr && std::strstr(line, " 0A ") != nullptr) found = true;
    }
    std::fclose(f);
    return found;
}

// openssl s_server for one connection, with extra arguments.
static pid_t startServer(const std::string& chain, const std::string& key, const std::string& extra, int accepts) {
    g_port = 20000 + (getpid() * 7 + std::rand()) % 20000;
    const std::string cmd = "exec openssl s_server -quiet -tls1_2 -naccept " + std::to_string(accepts) + " -rev -accept 127.0.0.1:" +
                            std::to_string(g_port) + " -cert " + chain + " -key " + key + " " + extra +
                            " </dev/null >" + g_dir + "/server.log 2>&1";
    const pid_t pid = fork();
    if (pid == 0) {
        execl("/bin/sh", "sh", "-c", cmd.c_str(), static_cast<char*>(nullptr));
        _exit(127);
    }
    // Wait until it listens. (A connection to look would use up -naccept 1.)
    for (int i = 0; i < 100 && !listening(g_port); ++i) std::this_thread::sleep_for(std::chrono::milliseconds(50));
    return pid;
}

static void stopServer(pid_t pid) {
    kill(pid, SIGTERM);
    int st;
    waitpid(pid, &st, 0);
}

static int connectTo(int port) {
    const int fd = ::socket(AF_INET, SOCK_STREAM, 0);
    sockaddr_in a{};
    a.sin_family = AF_INET;
    a.sin_port = htons(static_cast<uint16_t>(port));
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (::connect(fd, reinterpret_cast<sockaddr*>(&a), sizeof a) != 0) {
        ::close(fd);
        return -1;
    }
    return fd;
}

struct Outcome {
    bool handshake = false, echoed = false, heapBack = false;
    size_t heapParsed = 0, heapPeak = 0, heapKept = 0;
    uint32_t flags = 0;
    int error = 0;
    std::string alpn;
};

// One connection: the handshake, then a line sent and its reverse read.
static Outcome run(const MbedTlsClient::Config& t, std::string serverExtra,
                   const char* chain = nullptr, const char* key = nullptr, int connections = 1) {
    Outcome o;
    // s_server's -cert sends only the first certificate: the rest of the
    // chain (AWS sends its intermediate too) goes in -cert_chain.
    const std::string all = chain ? chain : tcServerChainPem;
    const size_t second = all.find("-----BEGIN", 1);
    const std::string c = writeFile("leaf.pem", all.substr(0, second).c_str());
    if (second != std::string::npos) {
        serverExtra += " -cert_chain " + writeFile("rest.pem", all.substr(second).c_str());
    }
    const std::string k = writeFile("key.pem", key ? key : tcServerKeyPem);
    const pid_t pid = startServer(c, k, serverExtra, connections);
    MbedTlsClient tls(t);
    if (!tls.begin()) { stopServer(pid); o.error = tls.error(); return o; }
    o.heapParsed = g_heapNow;   // the certificates and key, kept while the client lives
    // Each connection: the handshake, then a line sent and its reverse read
    // (the server takes `connections` of them, -naccept). o says how the
    // last one went; heapKept is what they left behind in all (the key's
    // own: below), heapPeak the most any took, and heapBack whether the last
    // gave back all it took.
    for (int n = 0; n < connections; ++n) {
        const size_t before = g_heapNow;
        g_heapPeak = g_heapNow;
        SockIo io;
        io.fd = connectTo(g_port);
        if (io.fd < 0) { o.handshake = false; break; }
        o.handshake = tls.handshake(io, 5000);
        o.flags = tls.verifyFlags();
        o.error = tls.error();
        o.alpn = tls.alpn() ? tls.alpn() : "";
        o.echoed = false;
        if (!o.handshake) std::printf("  (handshake: mbedTLS -0x%04X, verify flags 0x%X)\n", -o.error, o.flags);
        if (o.handshake) {
            const char line[] = "hello aws\n";
            std::string got;
            if (tls.write(reinterpret_cast<const uint8_t*>(line), sizeof line - 1, 2000) == sizeof line - 1) {
                uint8_t buf[64];
                for (int i = 0; i < 20 && got.find('\n') == std::string::npos; ++i) {
                    const int32_t r = tls.read(buf, sizeof buf, 250);
                    if (r < 0) break;
                    got.append(reinterpret_cast<char*>(buf), static_cast<size_t>(r));
                }
            }
            o.echoed = got == "swa olleh\n";
            tls.close();
        }
        ::close(io.fd);
        if (g_heapPeak - before > o.heapPeak) o.heapPeak = g_heapPeak - before;
        // The key keeps what its own operations made (an RSA key its
        // blinding values, growing to full size over its first two uses; an
        // EC key a table): kept, not taken again. The last connection must
        // give back all it took.
        o.heapKept += g_heapNow - before;
        o.heapBack = g_heapNow == before;
    }
    stopServer(pid);
    return o;
}

static MbedTlsClient::Config base() {
    MbedTlsClient::Config t;
    t.caPem = tcRootCaPem;
    t.serverName = "abc123-ats.broker.test";
    t.certPem = tcClientEcCertPem;
    t.keyPem = tcClientEcKeyPem;
    return t;
}

int main() {
    if (std::system("openssl version >/dev/null 2>&1") != 0) {
        std::printf("openssl not found: skipped\n");
        return 0;
    }
    char tmpl[] = "/tmp/mbedtls_client_test_XXXXXX";
    g_dir = mkdtemp(tmpl);
    std::srand(static_cast<unsigned>(time(nullptr)));
    const std::string devCa = writeFile("devca.pem", tcDeviceCaPem);
    const std::string mutual = "-Verify 1 -verify_return_error -CAfile " + devCa;
    mbedtls_platform_set_calloc_free(countCalloc, countFree);

    std::printf("against openssl s_server (TLS 1.2, RSA server chain, as AWS)\n");
    {
        Outcome o = run(base(), mutual + " -alpn x-amzn-mqtt-ca", nullptr, nullptr, 4);
        check(o.handshake, "mutual TLS with an EC P-256 client key (four connections)");
        std::printf("  (mbedTLS heap: %zu B parsed certificates and key, %zu B kept by the key from its first uses; "
                    "a connection's peak %zu B more)\n", o.heapParsed, o.heapKept, o.heapPeak);
        check(o.heapBack, "the fourth connection gives back everything it took");
        check(o.echoed, "data both ways");
        check(o.alpn.empty(), "no ALPN offered, none chosen");
    }
    {
        static const char* const alpn[] = {"x-amzn-mqtt-ca", nullptr};
        MbedTlsClient::Config t = base();
        t.certPem = tcClientRsaCertPem;
        t.keyPem = tcClientRsaKeyPem;
        t.alpn = alpn;
        Outcome o = run(t, mutual + " -alpn x-amzn-mqtt-ca", nullptr, nullptr, 4);
        check(o.handshake && o.echoed, "mutual TLS with an RSA 2048 client key (four connections)");
        std::printf("  (mbedTLS heap: %zu B parsed certificates and key, %zu B kept by the key from its first uses; "
                    "a connection's peak %zu B more)\n", o.heapParsed, o.heapKept, o.heapPeak);
        check(o.heapBack, "the fourth connection gives back everything it took");
        check(o.alpn == "x-amzn-mqtt-ca", "ALPN x-amzn-mqtt-ca chosen by the server");
    }
    {
        MbedTlsClient::Config t = base();
        t.certPem = t.keyPem = nullptr;
        Outcome o = run(t, "");
        check(o.handshake && o.echoed, "server-only TLS when the server asks for no certificate");
    }
    {
        MbedTlsClient::Config t = base();
        t.serverName = "broker.test";
        Outcome o = run(t, mutual);
        check(o.handshake, "the name in subjectAltName as well as under its wildcard");
    }

    std::printf("refusals\n");
    {
        MbedTlsClient::Config t = base();
        t.certPem = t.keyPem = nullptr;
        Outcome o = run(t, mutual);
        // TLS 1.2: the server's refusal is a fatal alert before its Finished.
        check(!o.handshake && o.error == MBEDTLS_ERR_SSL_FATAL_ALERT_MESSAGE && !o.echoed,
              "no client certificate where one is required: the server's alert ends the handshake");
    }
    {
        MbedTlsClient::Config t = base();
        t.certPem = tcStrangerCertPem;
        Outcome o = run(t, mutual);
        check(!o.handshake && o.error == MBEDTLS_ERR_SSL_FATAL_ALERT_MESSAGE && !o.echoed,
              "a client certificate from an unknown authority: refused by the server");
    }
    {
        Outcome o = run(base(), mutual, tcOtherServerChainPem);
        check(!o.handshake && (o.flags & MBEDTLS_X509_BADCERT_NOT_TRUSTED), "an untrusted server: refused (not trusted)");
    }
    {
        MbedTlsClient::Config t = base();
        t.serverName = "abc123-ats.elsewhere.test";
        Outcome o = run(t, mutual);
        check(!o.handshake && (o.flags & MBEDTLS_X509_BADCERT_CN_MISMATCH), "another name: refused (name)");
    }
    {
        MbedTlsClient::Config t = base();
        t.caPem = tcOtherRootCaPem;
        Outcome o = run(t, mutual);
        check(!o.handshake && o.flags != 0, "the right server with the wrong root trusted: refused");
    }

    std::string rm = "rm -rf " + g_dir;
    std::system(rm.c_str());
    std::printf("%s\n", g_failures ? "FAILED" : "all passed");
    return g_failures ? 1 : 0;
}
