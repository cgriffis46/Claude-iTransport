#!/bin/sh
# TEST ONLY: writes TlsClientCerts.h, the throwaway certificates the TLS
# client tests use. The keys end up public: never use them anywhere else.
#
#   sh make_tls_client_certs.sh > TlsClientCerts.h
#
# Shaped like AWS IoT Core's: the server's certificate is RSA 2048, for
# broker.test, issued by an intermediate under an RSA root (AWS: Amazon
# Root CA 1 -> Amazon RSA 2048 M0x -> *.iot.<region>.amazonaws.com). A
# second root ("other") issues a certificate for the same name, which the
# client must refuse. Devices' certificates come from their own authority
# (AWS's own for its console, or a CA registered with AWS): one with an EC
# P-256 key (made from a CSR) and one with RSA 2048 (as the AWS console
# makes them).
set -eu
d=$(mktemp -d)
trap 'rm -rf "$d"' EXIT
cd "$d"
DAYS=7300
q() { "$@" >/dev/null 2>&1; }

cat > ext.cnf <<'EOF'
[ca]
basicConstraints = critical,CA:TRUE
keyUsage = critical,keyCertSign,cRLSign
subjectKeyIdentifier = hash
authorityKeyIdentifier = keyid
[server]
basicConstraints = critical,CA:FALSE
keyUsage = critical,digitalSignature,keyEncipherment
extendedKeyUsage = serverAuth
subjectAltName = DNS:broker.test,DNS:*.broker.test
subjectKeyIdentifier = hash
authorityKeyIdentifier = keyid
[client]
basicConstraints = critical,CA:FALSE
keyUsage = critical,digitalSignature
extendedKeyUsage = clientAuth
subjectKeyIdentifier = hash
authorityKeyIdentifier = keyid
EOF

root() {   # name, CN
    q openssl genrsa -out "$1.key" 2048
    q openssl req -x509 -new -key "$1.key" -sha256 -days $DAYS -subj "/CN=$2" \
        -addext "basicConstraints=critical,CA:TRUE" -addext "keyUsage=critical,keyCertSign,cRLSign" -out "$1.crt"
}
issue() {  # name, key file, CN, issuer, section
    q openssl req -new -key "$2" -subj "/CN=$3" -out "$1.csr"
    q openssl x509 -req -in "$1.csr" -CA "$4.crt" -CAkey "$4.key" -CAcreateserial -sha256 -days $DAYS \
        -extfile ext.cnf -extensions "$5" -out "$1.crt"
}

root root "Test Root CA 1"
q openssl genrsa -out inter.key 2048
issue inter inter.key "Test RSA 2048 M01" root ca
q openssl genrsa -out server.key 2048
issue server server.key "*.broker.test" inter server

root other "Other Root CA"
issue otherserver server.key "broker.test" other server

q openssl ecparam -name prime256v1 -genkey -noout -out devca.key
q openssl req -x509 -new -key devca.key -sha256 -days $DAYS -subj "/CN=Test Device CA" \
    -addext "basicConstraints=critical,CA:TRUE" -addext "keyUsage=critical,keyCertSign,cRLSign" -out devca.crt
q openssl ecparam -name prime256v1 -genkey -noout -out ec.key.tmp
q openssl pkcs8 -topk8 -nocrypt -in ec.key.tmp -out clientec.key
issue clientec clientec.key "thing-ec" devca client
q openssl genrsa -traditional -out clientrsa.key 2048 2>/dev/null || q openssl genrsa -out clientrsa.key 2048
issue clientrsa clientrsa.key "thing-rsa" devca client
# A device certificate from an authority the broker doesn't know.
q openssl ecparam -name prime256v1 -genkey -noout -out strangeca.key
q openssl req -x509 -new -key strangeca.key -sha256 -days $DAYS -subj "/CN=Stranger CA" \
    -addext "basicConstraints=critical,CA:TRUE" -addext "keyUsage=critical,keyCertSign,cRLSign" -out strangeca.crt
issue stranger clientec.key "thing-stranger" strangeca client

cat server.crt inter.crt > serverchain.crt
cat otherserver.crt > otherchain.crt

emit() {   # C name, file
    printf 'static const char %s[] =\n' "$1"
    sed 's/^/    "/; s/$/\\n"/' "$2"
    printf '    ;\n'
}
echo "// TEST ONLY: throwaway certificates for the TLS client tests, made by"
echo "// make_tls_client_certs.sh (valid $DAYS days from $(date -u +%Y-%m-%d)). The keys"
echo "// are public: never use them anywhere else."
echo "#pragma once"
emit tcRootCaPem root.crt
emit tcOtherRootCaPem other.crt
emit tcServerChainPem serverchain.crt
emit tcServerKeyPem server.key
emit tcOtherServerChainPem otherchain.crt
emit tcDeviceCaPem devca.crt
emit tcClientEcCertPem clientec.crt
emit tcClientEcKeyPem clientec.key
emit tcClientRsaCertPem clientrsa.crt
emit tcClientRsaKeyPem clientrsa.key
emit tcStrangerCertPem stranger.crt
