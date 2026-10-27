#include "DeviceCert.h"
#include <cstring>
#include "mbedtls/asn1.h"
#include "mbedtls/ecp.h"
#include "mbedtls/oid.h"
#include "mbedtls/pk.h"
#include "mbedtls/x509.h"
#include "mbedtls/x509_crt.h"

namespace {

// A DNS name: labels of letters, digits and hyphens, dots between,
// 253 characters at most (RFC 1035 2.3.1, as hosts names are written).
bool dnsNameOk(const char* n) {
    const size_t len = n ? std::strlen(n) : 0;
    if (len == 0 || len > 253) return false;
    size_t label = 0;
    for (size_t i = 0; i < len; ++i) {
        const char c = n[i];
        if (c == '.') {
            if (label == 0) return false;
            label = 0;
            continue;
        }
        const bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-';
        if (!ok || ++label > 63) return false;
    }
    return label != 0;
}

// A common name that mbedTLS's "CN=..." parser takes as it is: printable
// ASCII without the characters RFC 4514 gives a meaning to.
bool commonNameOk(const char* n) {
    const size_t len = n ? std::strlen(n) : 0;
    if (len == 0 || len > 64) return false;   // ub-common-name, RFC 5280
    for (size_t i = 0; i < len; ++i) {
        const char c = n[i];
        if (c < 0x20 || c > 0x7E || std::strchr(",=+\\\"<>;#", c) != nullptr) return false;
    }
    return n[0] != ' ' && n[len - 1] != ' ';
}

// "YYYYMMDDhhmmss", a real date and time (mbedTLS checks only the length).
bool timeOk(const char* t) {
    if (t == nullptr || std::strlen(t) != 14) return false;
    int v[6] = {0};
    const int width[6] = {4, 2, 2, 2, 2, 2};
    for (int f = 0, i = 0; f < 6; ++f) {
        for (int k = 0; k < width[f]; ++k, ++i) {
            if (t[i] < '0' || t[i] > '9') return false;
            v[f] = v[f] * 10 + (t[i] - '0');
        }
    }
    const int year = v[0], month = v[1], day = v[2];
    if (year < 1950 || month < 1 || month > 12 || day < 1 || v[3] > 23 || v[4] > 59 || v[5] > 59) return false;
    static const int days[] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    const bool leap = (year % 4 == 0 && year % 100 != 0) || year % 400 == 0;
    return day <= days[month - 1] + (month == 2 && leap ? 1 : 0);
}

}  // namespace

int DeviceCert::make(const Request& rq, Rng rng, void* rngCtx, char* certPem, size_t certCap, char* keyPem,
                     size_t keyCap) {
    if (certPem && certCap) certPem[0] = 0;
    if (keyPem && keyCap) keyPem[0] = 0;
    if (rng == nullptr || certPem == nullptr || keyPem == nullptr || certCap == 0 || keyCap == 0) return -1;
    if (!commonNameOk(rq.commonName)) return -1;
    if (!timeOk(rq.notBefore) || !timeOk(rq.notAfter) || std::strcmp(rq.notBefore, rq.notAfter) >= 0) return -1;
    if (rq.dnsCount + rq.ipCount > kMaxNames) return -1;
    if ((rq.dnsCount && rq.dnsNames == nullptr) || (rq.ipCount && rq.ips == nullptr)) return -1;
    for (size_t i = 0; i < rq.dnsCount; ++i) {
        if (!dnsNameOk(rq.dnsNames[i])) return -1;
    }

    char subject[3 + 64 + 1];
    std::memcpy(subject, "CN=", 3);
    std::memcpy(subject + 3, rq.commonName, std::strlen(rq.commonName) + 1);

    mbedtls_pk_context key;
    mbedtls_x509write_cert crt;
    mbedtls_pk_init(&key);
    mbedtls_x509write_crt_init(&crt);

    // subjectAltName, in the order given: names, then addresses.
    mbedtls_x509_san_list san[kMaxNames];
    std::memset(san, 0, sizeof san);
    size_t nSan = 0;
    for (size_t i = 0; i < rq.dnsCount; ++i, ++nSan) {
        san[nSan].node.type = MBEDTLS_X509_SAN_DNS_NAME;
        san[nSan].node.san.unstructured_name.tag = MBEDTLS_ASN1_IA5_STRING;
        san[nSan].node.san.unstructured_name.p =
            reinterpret_cast<unsigned char*>(const_cast<char*>(rq.dnsNames[i]));
        san[nSan].node.san.unstructured_name.len = std::strlen(rq.dnsNames[i]);
    }
    for (size_t i = 0; i < rq.ipCount; ++i, ++nSan) {
        san[nSan].node.type = MBEDTLS_X509_SAN_IP_ADDRESS;
        san[nSan].node.san.unstructured_name.p = const_cast<unsigned char*>(rq.ips[i]);
        san[nSan].node.san.unstructured_name.len = 4;
    }
    // mbedTLS writes the list last entry first: link it backwards so the
    // certificate lists them in the order given.
    for (size_t i = 1; i < nSan; ++i) san[i].next = &san[i - 1];
    mbedtls_x509_san_list* sanHead = nSan ? &san[nSan - 1] : nullptr;

    // extendedKeyUsage: serverAuth only.
    mbedtls_asn1_sequence eku;
    std::memset(&eku, 0, sizeof eku);
    eku.buf.tag = MBEDTLS_ASN1_OID;
    eku.buf.p = reinterpret_cast<unsigned char*>(const_cast<char*>(MBEDTLS_OID_SERVER_AUTH));
    eku.buf.len = MBEDTLS_OID_SIZE(MBEDTLS_OID_SERVER_AUTH);

    unsigned char serial[16];
    int err = mbedtls_pk_setup(&key, mbedtls_pk_info_from_type(MBEDTLS_PK_ECKEY));
    if (err == 0) err = mbedtls_ecp_gen_key(MBEDTLS_ECP_DP_SECP256R1, mbedtls_pk_ec(key), rng, rngCtx);
    if (err == 0) err = rng(rngCtx, serial, sizeof serial);
    if (err == 0) {
        serial[0] = static_cast<unsigned char>((serial[0] & 0x7F) | 0x40);   // positive, and 16 bytes long
        mbedtls_x509write_crt_set_version(&crt, MBEDTLS_X509_CRT_VERSION_3);
        mbedtls_x509write_crt_set_md_alg(&crt, MBEDTLS_MD_SHA256);
        mbedtls_x509write_crt_set_subject_key(&crt, &key);
        mbedtls_x509write_crt_set_issuer_key(&crt, &key);
        err = mbedtls_x509write_crt_set_subject_name(&crt, subject);
    }
    if (err == 0) err = mbedtls_x509write_crt_set_issuer_name(&crt, subject);
    if (err == 0) err = mbedtls_x509write_crt_set_serial_raw(&crt, serial, sizeof serial);
    if (err == 0) err = mbedtls_x509write_crt_set_validity(&crt, rq.notBefore, rq.notAfter);
    if (err == 0) err = mbedtls_x509write_crt_set_basic_constraints(&crt, 0, -1);
    if (err == 0) err = mbedtls_x509write_crt_set_key_usage(&crt, MBEDTLS_X509_KU_DIGITAL_SIGNATURE);
    if (err == 0) err = mbedtls_x509write_crt_set_ext_key_usage(&crt, &eku);
    if (err == 0 && sanHead) err = mbedtls_x509write_crt_set_subject_alternative_name(&crt, sanHead);
    if (err == 0) err = mbedtls_x509write_crt_pem(&crt, reinterpret_cast<unsigned char*>(certPem), certCap, rng, rngCtx);
    if (err == 0) err = mbedtls_pk_write_key_pem(&key, reinterpret_cast<unsigned char*>(keyPem), keyCap);

    mbedtls_x509write_crt_free(&crt);
    mbedtls_pk_free(&key);
    std::memset(serial, 0, sizeof serial);
    if (err != 0) {
        std::memset(certPem, 0, certCap);
        std::memset(keyPem, 0, keyCap);
        return err < 0 ? err : -1;
    }
    return 0;
}
