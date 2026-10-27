#pragma once
#include <cstddef>
#include <cstdint>

// A device's own TLS certificate, made on the device the first time it
// starts (an ESP32 sensor box, before anyone has set it up): a new ECDSA
// P-256 key and a self-signed certificate for it, both PEM, ready for
// MbedTlsServer::Config::certPem / keyPem and for keeping in NVS.
//
//     const char* dns[] = {"bucket-1a2b.local"};
//     const uint8_t ips[][4] = {{192, 168, 4, 1}};
//     DeviceCert::Request rq;
//     rq.commonName = "DWC bucket 1a2b";  rq.dnsNames = dns;  rq.dnsCount = 1;
//     rq.ips = ips;  rq.ipCount = 1;
//     int err = DeviceCert::make(rq, rng, rngCtx, certPem, sizeof certPem, keyPem, sizeof keyPem);
//
// Self-signed: a browser warns the first time (it can't know the device),
// and once the exception is made, or the certificate is installed as
// trusted, every later visit is checked against this very key. That is
// what keeps a password typed into the page from being read off the
// network. The certificate is an end entity, not a CA (basicConstraints
// CA:FALSE): installing it as trusted can't vouch for anything else.
// Browsers want the names in subjectAltName (they ignore the CN), so give
// every address and name the page is reached by: the access point's
// address, the station address if it's fixed, a .local name.
//
// rng: mbedTLS's f_rng shape, of cryptographic quality, already seeded
// (a CTR_DRBG on the hardware RNG). The key, the serial number (16 random
// bytes) and nothing else come from it; signatures are deterministic
// where mbedTLS is built so (MBEDTLS_ECDSA_DETERMINISTIC).
//
// Validity: notBefore and notAfter as mbedTLS takes them,
// "YYYYMMDDhhmmss" UTC. A device without a clock at first start can't
// know the date, so the defaults cover 2025 to 2049 (UTCTime's last year).
//
// Needs mbedTLS with MBEDTLS_X509_CRT_WRITE_C, MBEDTLS_PK_WRITE_C and
// MBEDTLS_PEM_WRITE_C (tls/config/inet_mbedtls_config.h has them, as
// ESP-IDF's default configuration does). Blocking: generating the key and
// signing take tens of ms on a desktop and, by estimate, a second or two
// on an ESP32-S3 without its ECC hardware. Run it once, at first start,
// before the web server.
namespace DeviceCert {

typedef int (*Rng)(void* ctx, unsigned char* out, size_t len);

struct Request {
    const char*          commonName = "device";
    const char* const*   dnsNames = nullptr;     // subjectAltName dNSName entries
    size_t               dnsCount = 0;
    const uint8_t      (*ips)[4] = nullptr;      // subjectAltName iPAddress entries (IPv4)
    size_t               ipCount = 0;
    const char*          notBefore = "20250101000000";
    const char*          notAfter = "20491231235959";
};

static constexpr size_t kMaxNames = 8;           // dnsCount + ipCount
static constexpr size_t kCertPemBytes = 1024;    // room enough for a few names
static constexpr size_t kKeyPemBytes = 256;

// 0, with both PEMs written (each NUL-terminated); otherwise mbedTLS's
// negative error code, or -1 for a request it won't make (no common name,
// more than kMaxNames names, a name with characters a DNS name can't
// have, a date that isn't one or notBefore not before notAfter, no rng),
// and the outputs are left empty. Fails rather than cuts
// when a buffer is too small.
int make(const Request& rq, Rng rng, void* rngCtx, char* certPem, size_t certCap, char* keyPem, size_t keyCap);

}  // namespace DeviceCert
