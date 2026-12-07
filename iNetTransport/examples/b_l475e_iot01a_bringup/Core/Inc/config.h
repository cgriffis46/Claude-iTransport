/*
 * config.h — what the B-L475E-IOT01A bring-up does. Every setting can also
 * be given to CMake (-DWIFI_SSID=..., -DWIFI_SPI_PRESCALER=...).
 */
#ifndef BRINGUP_CONFIG_H
#define BRINGUP_CONFIG_H

/* The network and passphrase: -DWIFI_SSID/-DWIFI_PASS, or Core/Inc/wifi_secrets.h
 * (git-ignored; copy wifi_secrets.h.example). A 2.4 GHz network. */
#if !defined(WIFI_SSID) && defined(__has_include)
#if __has_include("wifi_secrets.h")
#include "wifi_secrets.h"
#endif
#endif
#ifndef WIFI_SSID
#define WIFI_SSID "your-ssid"
#endif
#ifndef WIFI_PASS
#define WIFI_PASS "your-passphrase"
#endif

/* SPI3's clock for the module: 80 MHz / 8 = 10 MHz, ST's (its comment: the
 * module takes up to 20 MHz). Zephyr runs it at 2 MHz: /32 is 2.5 MHz, and
 * slow enough for a 10 MS/s logic analyser to decode. */
#ifndef WIFI_SPI_PRESCALER
#define WIFI_SPI_PRESCALER SPI_BAUDRATEPRESCALER_8
#endif

/* WAKEUP's level while running: 0 as ST's es_wifi_io.c drives it, 1 as
 * Zephyr's devicetree (active high). Which the module wants isn't known here. */
#ifndef WIFI_WAKE_HIGH
#define WIFI_WAKE_HIGH 0
#endif

/* The web HMI (web.cpp; CMake's WEB_HMI, on by default, not in the AWS
 * build): the HMI page on port 80, WEB_CLIENTS connections at once. */
#ifndef BRINGUP_WEB
#define BRINGUP_WEB 0
#endif
#ifndef WEB_CLIENTS
#define WEB_CLIENTS 2
#endif

/* Echo clients served at once. The module has four sockets: with the web
 * HMI's two, one echo client and one spare. */
#ifndef WIFI_ECHO_CLIENTS
#if BRINGUP_WEB
#define WIFI_ECHO_CLIENTS 1
#else
#define WIFI_ECHO_CLIENTS 3
#endif
#endif

/* The AWS build (CMake builds it as b_l475e_iot01a_aws when MBEDTLS_DIR is
 * given): after DNS, AWS IoT Core over MQTT on mutual TLS instead of the echo
 * service. The thing: -DAWS_ENDPOINT/... or Core/Inc/aws_secrets.h
 * (git-ignored; copy aws_secrets.h.example). */
#ifndef BRINGUP_AWS
#define BRINGUP_AWS 0
#endif
#if BRINGUP_AWS
#if !defined(AWS_ENDPOINT) && defined(__has_include)
#if __has_include("aws_secrets.h")
#include "aws_secrets.h"
#endif
#endif
#ifndef AWS_ENDPOINT
#define AWS_ENDPOINT "your-endpoint-ats.iot.us-east-1.amazonaws.com"
#define AWS_NO_THING 1
#endif
#ifndef AWS_THING_NAME
#define AWS_THING_NAME "your-thing"
#endif
#ifndef AWS_DEVICE_CERT
#define AWS_DEVICE_CERT ""
#endif
#ifndef AWS_DEVICE_KEY
#define AWS_DEVICE_KEY ""
#endif
/* How often the status is published, ms. */
#ifndef AWS_PUBLISH_MS
#define AWS_PUBLISH_MS 30000
#endif
/* The MQTT thread's stack, bytes: the TLS handshake (RSA, ECC) runs on it. */
#ifndef AWS_MQTT_STACK
#define AWS_MQTT_STACK 6144
#endif
#endif

/* How often the statistics line is logged, ms. */
#ifndef STATS_PERIOD_MS
#define STATS_PERIOD_MS 10000
#endif

#endif /* BRINGUP_CONFIG_H */
