#include "MbedTlsClient.h"
#include <cstring>

namespace {
// mbedTLS's own code for a failed send (net_sockets.h, which this build
// doesn't otherwise need).
constexpr int kSendFailed = -0x004E;

// PEM parsing wants the terminating NUL counted.
int parseCrt(mbedtls_x509_crt* c, const char* pem) {
    return mbedtls_x509_crt_parse(c, reinterpret_cast<const unsigned char*>(pem), std::strlen(pem) + 1);
}
}  // namespace

MbedTlsClient::MbedTlsClient(const Config& cfg) : cfg_(cfg) {
    mbedtls_entropy_init(&entropy_);
    mbedtls_ctr_drbg_init(&drbg_);
    mbedtls_x509_crt_init(&ca_);
    mbedtls_x509_crt_init(&cert_);
    mbedtls_pk_init(&key_);
    mbedtls_ssl_config_init(&conf_);
    mbedtls_ssl_init(&ssl_);
}

MbedTlsClient::~MbedTlsClient() {
    mbedtls_ssl_free(&ssl_);
    mbedtls_ssl_config_free(&conf_);
    mbedtls_pk_free(&key_);
    mbedtls_x509_crt_free(&cert_);
    mbedtls_x509_crt_free(&ca_);
    mbedtls_ctr_drbg_free(&drbg_);
    mbedtls_entropy_free(&entropy_);
}

bool MbedTlsClient::begin() {
    if (ready_) return true;
    // Never optimistically safe: no authority or no name to check is no
    // connection, rather than one to whoever answers.
    const bool ownCert = cfg_.certPem != nullptr || cfg_.keyPem != nullptr;
    if (cfg_.caPem == nullptr || cfg_.serverName == nullptr || *cfg_.serverName == 0 ||
        (ownCert && (cfg_.certPem == nullptr || cfg_.keyPem == nullptr))) {
        error_ = MBEDTLS_ERR_SSL_BAD_INPUT_DATA;
        return false;
    }
    const char* pers = cfg_.personalization ? cfg_.personalization : "";
    if ((error_ = mbedtls_ctr_drbg_seed(&drbg_, mbedtls_entropy_func, &entropy_,
                                        reinterpret_cast<const unsigned char*>(pers), std::strlen(pers))) != 0 ||
        (error_ = parseCrt(&ca_, cfg_.caPem)) != 0) {
        return false;
    }
    if (ownCert &&
        ((error_ = parseCrt(&cert_, cfg_.certPem)) != 0 ||
         (error_ = mbedtls_pk_parse_key(&key_, reinterpret_cast<const unsigned char*>(cfg_.keyPem),
                                        std::strlen(cfg_.keyPem) + 1, nullptr, 0, mbedtls_ctr_drbg_random,
                                        &drbg_)) != 0)) {
        return false;
    }
    if ((error_ = mbedtls_ssl_config_defaults(&conf_, MBEDTLS_SSL_IS_CLIENT, MBEDTLS_SSL_TRANSPORT_STREAM,
                                              MBEDTLS_SSL_PRESET_DEFAULT)) != 0) {
        return false;
    }
    mbedtls_ssl_conf_rng(&conf_, mbedtls_ctr_drbg_random, &drbg_);
    mbedtls_ssl_conf_min_tls_version(&conf_, MBEDTLS_SSL_VERSION_TLS1_2);
    mbedtls_ssl_conf_max_tls_version(&conf_, MBEDTLS_SSL_VERSION_TLS1_2);
    mbedtls_ssl_conf_authmode(&conf_, MBEDTLS_SSL_VERIFY_REQUIRED);
    mbedtls_ssl_conf_ca_chain(&conf_, &ca_, nullptr);
    if (ownCert && (error_ = mbedtls_ssl_conf_own_cert(&conf_, &cert_, &key_)) != 0) return false;
    // mbedTLS keeps the list and never writes to it; its prototype just
    // isn't const all the way down.
    if (cfg_.alpn != nullptr && cfg_.alpn[0] != nullptr &&
        (error_ = mbedtls_ssl_conf_alpn_protocols(&conf_, const_cast<const char**>(cfg_.alpn))) != 0) {
        return false;
    }
    ready_ = true;
    return true;
}

int MbedTlsClient::sendCb(void* self, const unsigned char* buf, size_t len) {
    MbedTlsClient* c = static_cast<MbedTlsClient*>(self);
    const int32_t n = c->io_->send(buf, len, c->timeoutMs_);
    return n > 0 ? static_cast<int>(n) : kSendFailed;
}

// The timeout mbedTLS passes is its configuration's; each call's own
// (timeoutMs_) is the one that counts.
int MbedTlsClient::recvCb(void* self, unsigned char* buf, size_t len, uint32_t) {
    MbedTlsClient* c = static_cast<MbedTlsClient*>(self);
    const int32_t n = c->io_->recv(buf, len, c->timeoutMs_);
    if (n > 0) return static_cast<int>(n);
    if (n == 0) return MBEDTLS_ERR_SSL_TIMEOUT;
    return 0;   // the peer closed: mbedTLS reports MBEDTLS_ERR_SSL_CONN_EOF
}

bool MbedTlsClient::handshake(TlsIo& conn, uint32_t timeout) {
    close();
    verify_ = 0;
    alpn_ = nullptr;
    if (!ready_) {
        ++failures_;
        return false;
    }
    io_ = &conn;
    timeoutMs_ = timeout;   // per read: the server's flight can come in pieces
    if ((error_ = mbedtls_ssl_setup(&ssl_, &conf_)) != 0 ||   // allocates the record buffers
        (error_ = mbedtls_ssl_set_hostname(&ssl_, cfg_.serverName)) != 0) {
        mbedtls_ssl_free(&ssl_);
        mbedtls_ssl_init(&ssl_);
        ++failures_;
        return false;
    }
    setUp_ = true;
    mbedtls_ssl_set_bio(&ssl_, this, sendCb, nullptr, recvCb);
    int r;
    do {
        r = mbedtls_ssl_handshake(&ssl_);
    } while (r == MBEDTLS_ERR_SSL_WANT_READ || r == MBEDTLS_ERR_SSL_WANT_WRITE);
    if (r != 0) {
        error_ = r;
        verify_ = mbedtls_ssl_get_verify_result(&ssl_);
        if (verify_ == static_cast<uint32_t>(-1)) verify_ = 0;   // not got as far as the certificate
        ++failures_;
        close();
        return false;
    }
    error_ = 0;
    alpn_ = mbedtls_ssl_get_alpn_protocol(&ssl_);
    open_ = true;
    ++handshakes_;
    return true;
}

int32_t MbedTlsClient::read(uint8_t* buf, size_t len, uint32_t timeout) {
    if (!open_) return -1;
    timeoutMs_ = timeout;
    for (;;) {
        const int r = mbedtls_ssl_read(&ssl_, buf, len);
        if (r > 0) return r;
        if (r == MBEDTLS_ERR_SSL_TIMEOUT) return 0;
        if (r == MBEDTLS_ERR_SSL_WANT_READ || r == MBEDTLS_ERR_SSL_WANT_WRITE) continue;
        error_ = r;
        open_ = false;   // close_notify, the connection gone, or an error
        return -1;
    }
}

int32_t MbedTlsClient::write(const uint8_t* buf, size_t len, uint32_t timeout) {
    if (!open_) return -1;
    timeoutMs_ = timeout;
    size_t done = 0;
    while (done < len) {
        const int r = mbedtls_ssl_write(&ssl_, buf + done, len - done);
        if (r > 0) {
            done += static_cast<size_t>(r);
        } else if (r != MBEDTLS_ERR_SSL_WANT_WRITE && r != MBEDTLS_ERR_SSL_WANT_READ) {
            error_ = r;
            open_ = false;
            return -1;
        }
    }
    return static_cast<int32_t>(len);
}

size_t MbedTlsClient::pending() const {
    return open_ ? mbedtls_ssl_get_bytes_avail(&ssl_) : 0;
}

void MbedTlsClient::close() {
    if (open_) {
        timeoutMs_ = 1000;
        mbedtls_ssl_close_notify(&ssl_);
        open_ = false;
    }
    if (setUp_) {
        mbedtls_ssl_free(&ssl_);   // the record buffers go back to the heap
        mbedtls_ssl_init(&ssl_);
        setUp_ = false;
    }
}
