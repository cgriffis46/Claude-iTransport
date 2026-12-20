// Added to iNetTransport's inet_mbedtls_config.h for barcode_node (through
// MBEDTLS_USER_CONFIG_FILE, which mbedTLS 3.6 includes after the main
// configuration). The MCU configuration has no clock; a Pi has one (set by
// NTP before the node starts: systemd's time-sync.target), so here the
// certificates' dates are checked too: an expired or not yet valid
// certificate, the broker's or ours, fails the handshake.
// Entropy is the OS's (getrandom()), as on a PC: INET_TLS_HARDWARE_RNG is
// not defined for this build.
#pragma once

#define MBEDTLS_HAVE_TIME
#define MBEDTLS_HAVE_TIME_DATE
