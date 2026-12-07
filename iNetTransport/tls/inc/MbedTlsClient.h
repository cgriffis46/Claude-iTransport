#pragma once
#include <cstddef>
#include <cstdint>
#include "iTls.h"
#include "mbedtls/ctr_drbg.h"
#include "mbedtls/entropy.h"
#include "mbedtls/pk.h"
#include "mbedtls/ssl.h"
#include "mbedtls/x509_crt.h"

// One TLS 1.2 client connection on mbedTLS: an iTlsSession for
// xMqttClient (Config::tls), with the server checked against the given
// authorities and name, and an optional client certificate (mutual TLS,
// as AWS IoT Core asks for on port 8883):
//
//     MbedTlsClient::Config t;
//     t.caPem = amazonRootCa1Pem;                 // whom to trust
//     t.serverName = "xxxx-ats.iot.us-east-1.amazonaws.com";
//     t.certPem = deviceCertPem;  t.keyPem = deviceKeyPem;
//     static MbedTlsClient tls(t);
//     tls.begin();
//     mqttCfg.tls = &tls;  mqttCfg.port = 8883;
//
// The server's certificate must chain to caPem and name serverName
// (subjectAltName or CN); without MBEDTLS_HAVE_TIME_DATE (the embedded
// configuration: no clock) its dates are not checked. Offered: ECDHE
// with an RSA or ECDSA server certificate, AES-GCM or ChaCha20-Poly1305
// (tls/config/inet_mbedtls_config.h). The client key may be RSA or
// EC P-256.
//
// The record buffers (16 KB in, 4 KB out, and state: about 25 KB) come
// from mbedTLS's calloc for as long as a connection is open (handshake()
// to close()); point that at the FreeRTOS heap. The certificates and key
// are parsed once, in begin(), and kept (a few KB).
//
// Not thread safe: one connection, used by one thread at a time (or
// under its user's lock, as xMqttClient does).
class MbedTlsClient : public iTlsSession {
public:
    struct Config {
        const char*        caPem = nullptr;        // the authorities the server must chain to (PEM)
        const char*        serverName = nullptr;   // checked against the certificate, and sent (SNI)
        const char*        certPem = nullptr;      // optional: our certificate (PEM) ...
        const char*        keyPem = nullptr;       // ... and its private key (PEM, unencrypted)
        const char* const* alpn = nullptr;         // optional: protocols offered, a nullptr-ended list
        const char*        personalization = "iNetTransport TLS client";
    };

    explicit MbedTlsClient(const Config& cfg);
    ~MbedTlsClient() override;

    MbedTlsClient(const MbedTlsClient&) = delete;
    MbedTlsClient& operator=(const MbedTlsClient&) = delete;

    // Seeds the random generator and parses the certificates and key.
    // false: see error() (mbedTLS's code).
    bool begin();

    bool    handshake(TlsIo& io, uint32_t timeoutMs) override;
    int32_t read(uint8_t* buf, size_t len, uint32_t timeoutMs) override;
    int32_t write(const uint8_t* buf, size_t len, uint32_t timeoutMs) override;
    void    close() override;
    size_t  pending() const override;

    // The last mbedTLS error (0: none), and why the server's certificate
    // was refused (MBEDTLS_X509_BADCERT_* flags; 0 when it wasn't).
    int      error() const { return error_; }
    uint32_t verifyFlags() const { return verify_; }
    // The protocol the server chose from Config::alpn, or nullptr.
    const char* alpn() const { return alpn_; }

    uint32_t handshakes() const { return handshakes_; }
    uint32_t handshakeFailures() const { return failures_; }

private:
    static int sendCb(void* self, const unsigned char* buf, size_t len);
    static int recvCb(void* self, unsigned char* buf, size_t len, uint32_t timeout);

    Config                   cfg_;
    bool                     ready_ = false, setUp_ = false, open_ = false;
    int                      error_ = 0;
    uint32_t                 verify_ = 0;
    const char*              alpn_ = nullptr;
    TlsIo*                   io_ = nullptr;
    uint32_t                 timeoutMs_ = 0;
    mbedtls_entropy_context  entropy_;
    mbedtls_ctr_drbg_context drbg_;
    mbedtls_x509_crt         ca_;
    mbedtls_x509_crt         cert_;
    mbedtls_pk_context       key_;
    mbedtls_ssl_config       conf_;
    mbedtls_ssl_context      ssl_;
    uint32_t                 handshakes_ = 0, failures_ = 0;
};
