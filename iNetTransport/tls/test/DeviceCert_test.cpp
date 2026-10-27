// Host test for DeviceCert: a key and self-signed certificate made the way
// a device makes them at first start, read back by OpenSSL (`openssl x509
// -text`, `openssl pkey`, `openssl verify`) and by mbedTLS, and refused
// requests. Tls_test serves HTTPS with one to curl.
//
// Built by iNetTransport's CMake with MBEDTLS_DIR (needs openssl on PATH).
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <unistd.h>
#include "DeviceCert.h"
#include "mbedtls/ctr_drbg.h"
#include "mbedtls/entropy.h"
#include "mbedtls/pk.h"
#include "mbedtls/x509_crt.h"

static int g_failures = 0;
static void check(bool ok, const char* what) {
    std::printf("  %s  %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) ++g_failures;
}
static bool has(const std::string& s, const std::string& part) { return s.find(part) != std::string::npos; }

static std::string run(const std::string& cmd) {
    std::string out;
    FILE* p = popen(cmd.c_str(), "r");
    if (!p) return out;
    char buf[512];
    size_t n;
    while ((n = std::fread(buf, 1, sizeof buf, p)) > 0) out.append(buf, n);
    pclose(p);
    return out;
}
static std::string toFile(const char* text) {
    char name[] = "/tmp/devcert_XXXXXX";
    const int fd = mkstemp(name);
    if (fd < 0) return "";
    if (::write(fd, text, std::strlen(text)) < 0) { ::close(fd); return ""; }
    ::close(fd);
    return name;
}

static int failingRng(void*, unsigned char*, size_t) { return -1; }

int main() {
    mbedtls_entropy_context entropy;
    mbedtls_ctr_drbg_context drbg;
    mbedtls_entropy_init(&entropy);
    mbedtls_ctr_drbg_init(&drbg);
    const char pers[] = "DeviceCert_test";
    if (mbedtls_ctr_drbg_seed(&drbg, mbedtls_entropy_func, &entropy, reinterpret_cast<const unsigned char*>(pers),
                              sizeof pers - 1) != 0) {
        std::printf("no entropy\n");
        return 1;
    }

    std::printf("make\n");
    const char* dns[] = {"bucket-1a2b.local", "bucket"};
    const uint8_t ips[][4] = {{192, 168, 4, 1}, {10, 0, 0, 23}};
    DeviceCert::Request rq;
    rq.commonName = "DWC bucket 1a2b";
    rq.dnsNames = dns;
    rq.dnsCount = 2;
    rq.ips = ips;
    rq.ipCount = 2;
    char cert[DeviceCert::kCertPemBytes], key[DeviceCert::kKeyPemBytes];
    int err = DeviceCert::make(rq, mbedtls_ctr_drbg_random, &drbg, cert, sizeof cert, key, sizeof key);
    check(err == 0, "made");
    check(has(cert, "-----BEGIN CERTIFICATE-----") && has(key, "-----BEGIN EC PRIVATE KEY-----"), "both PEM");
    std::printf("    (certificate %zu bytes, key %zu)\n", std::strlen(cert), std::strlen(key));

    std::printf("as OpenSSL reads it\n");
    const std::string cf = toFile(cert), kf = toFile(key);
    const std::string text = run("openssl x509 -in " + cf + " -noout -text 2>&1");
    check(has(text, "Version: 3"), "X.509 v3");
    check(has(text, "Signature Algorithm: ecdsa-with-SHA256"), "ECDSA with SHA-256");
    check(has(text, "ASN1 OID: prime256v1") || has(text, "NIST CURVE: P-256"), "a P-256 key");
    check(has(text, "Subject: CN") && has(text, "DWC bucket 1a2b") && has(text, "Issuer: CN"), "subject and issuer the CN");
    check(has(text, "Not Before: Jan  1 00:00:00 2025 GMT") && has(text, "Not After : Dec 31 23:59:59 2049 GMT"),
          "valid 2025 to 2049");
    check(has(text, "CA:FALSE"), "basicConstraints CA:FALSE");
    check(has(text, "Digital Signature") && has(text, "TLS Web Server Authentication"),
          "keyUsage digitalSignature, extendedKeyUsage serverAuth");
    check(has(text, "DNS:bucket-1a2b.local, DNS:bucket, IP Address:192.168.4.1, IP Address:10.0.0.23"),
          "subjectAltName: the names and addresses");
    const std::string serial = run("openssl x509 -in " + cf + " -noout -serial 2>&1");
    check(serial.size() == std::strlen("serial=") + 32 + 1, "a 16 byte serial");
    check(has(run("openssl pkey -in " + kf + " -noout -check 2>&1"), "Key is valid"), "the key checks out");
    check(run("openssl x509 -in " + cf + " -noout -pubkey") == run("openssl pkey -in " + kf + " -pubout"),
          "the certificate's key is the key's");
    check(has(run("openssl verify -CAfile " + cf + " " + cf + " 2>&1"), ": OK"),
          "openssl verify: OK against itself as the trust anchor");
    check(has(run("openssl verify -CAfile " + cf + " -purpose sslserver " + cf + " 2>&1"), ": OK"),
          "and for the TLS server purpose");

    std::printf("as mbedTLS reads it\n");
    mbedtls_x509_crt crt;
    mbedtls_x509_crt_init(&crt);
    err = mbedtls_x509_crt_parse(&crt, reinterpret_cast<const unsigned char*>(cert), std::strlen(cert) + 1);
    check(err == 0, "parsed");
    uint32_t flags = 0;
    err = mbedtls_x509_crt_verify(&crt, &crt, nullptr, "bucket-1a2b.local", &flags, nullptr, nullptr);
    check(err == 0 && flags == 0, "verified against itself, by its DNS name");
    err = mbedtls_x509_crt_verify(&crt, &crt, nullptr, "other.local", &flags, nullptr, nullptr);
    check(err != 0 && (flags & MBEDTLS_X509_BADCERT_CN_MISMATCH), "another name: mismatch");
    mbedtls_x509_crt_free(&crt);
    mbedtls_pk_context pk;
    mbedtls_pk_init(&pk);
    err = mbedtls_pk_parse_key(&pk, reinterpret_cast<const unsigned char*>(key), std::strlen(key) + 1, nullptr, 0,
                               mbedtls_ctr_drbg_random, &drbg);
    check(err == 0 && mbedtls_pk_get_type(&pk) == MBEDTLS_PK_ECKEY, "the key parses");
    mbedtls_pk_free(&pk);

    std::printf("each device its own\n");
    char cert2[DeviceCert::kCertPemBytes], key2[DeviceCert::kKeyPemBytes];
    check(DeviceCert::make(rq, mbedtls_ctr_drbg_random, &drbg, cert2, sizeof cert2, key2, sizeof key2) == 0 &&
              std::strcmp(key, key2) != 0 && std::strcmp(cert, cert2) != 0,
          "a second one: another key and certificate");
    const std::string cf2 = toFile(cert2);
    check(!has(run("openssl verify -CAfile " + cf2 + " " + cf + " 2>&1"), ": OK"), "one doesn't vouch for the other");
    check(run("openssl x509 -in " + cf + " -noout -serial") != run("openssl x509 -in " + cf2 + " -noout -serial"),
          "different serials");

    DeviceCert::Request bare;
    bare.commonName = "plain";
    check(DeviceCert::make(bare, mbedtls_ctr_drbg_random, &drbg, cert2, sizeof cert2, key2, sizeof key2) == 0 &&
              !has(run("openssl x509 -noout -text -in " + toFile(cert2)), "Subject Alternative Name"),
          "no names: no subjectAltName");

    std::printf("refused\n");
    auto refused = [&](const DeviceCert::Request& r, size_t cc, size_t kc, DeviceCert::Rng g) {
        std::memset(cert2, 'x', sizeof cert2);
        std::memset(key2, 'x', sizeof key2);
        const int e = DeviceCert::make(r, g, &drbg, cert2, cc, key2, kc);
        return e != 0 && cert2[0] == 0 && key2[0] == 0;
    };
    DeviceCert::Request r = rq;
    r.commonName = "a,b";
    check(refused(r, sizeof cert2, sizeof key2, mbedtls_ctr_drbg_random), "a comma in the CN");
    r.commonName = "";
    check(refused(r, sizeof cert2, sizeof key2, mbedtls_ctr_drbg_random), "an empty CN");
    r.commonName = nullptr;
    check(refused(r, sizeof cert2, sizeof key2, mbedtls_ctr_drbg_random), "no CN");
    r = rq;
    const char* badDns[] = {"bucket_1.local"};
    r.dnsNames = badDns;
    r.dnsCount = 1;
    check(refused(r, sizeof cert2, sizeof key2, mbedtls_ctr_drbg_random), "an underscore in a DNS name");
    const char* dotDns[] = {"bucket..local"};
    r.dnsNames = dotDns;
    check(refused(r, sizeof cert2, sizeof key2, mbedtls_ctr_drbg_random), "an empty label");
    r = rq;
    r.dnsCount = 7;
    check(refused(r, sizeof cert2, sizeof key2, mbedtls_ctr_drbg_random), "more than kMaxNames names");
    check(refused(rq, 300, sizeof key2, mbedtls_ctr_drbg_random), "certificate buffer too small: fails, not cut");
    check(refused(rq, sizeof cert2, 100, mbedtls_ctr_drbg_random), "key buffer too small");
    check(refused(rq, sizeof cert2, sizeof key2, failingRng), "no random numbers");
    check(refused(rq, sizeof cert2, sizeof key2, nullptr), "no generator");
    r = rq;
    r.notAfter = "20491331000000";
    check(refused(r, sizeof cert2, sizeof key2, mbedtls_ctr_drbg_random), "month 13");
    r.notAfter = "20490229000000";
    check(refused(r, sizeof cert2, sizeof key2, mbedtls_ctr_drbg_random), "29 February in a common year");
    r.notAfter = "20480229000000";
    check(!refused(r, sizeof cert2, sizeof key2, mbedtls_ctr_drbg_random), "29 February 2048: taken");
    r.notAfter = "2049123123595";
    check(refused(r, sizeof cert2, sizeof key2, mbedtls_ctr_drbg_random), "13 digits");
    r.notAfter = r.notBefore;
    check(refused(r, sizeof cert2, sizeof key2, mbedtls_ctr_drbg_random), "notAfter not after notBefore");

    if (!g_failures) for (const std::string& f : {cf, kf, cf2}) ::unlink(f.c_str());
    else std::printf("    (kept %s)\n", cf.c_str());
    mbedtls_ctr_drbg_free(&drbg);
    mbedtls_entropy_free(&entropy);
    std::printf("%s\n", g_failures ? "FAILED" : "all passed");
    return g_failures ? 1 : 0;
}
