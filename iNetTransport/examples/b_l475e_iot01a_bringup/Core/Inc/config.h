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
 * build): the HMI page on port WEB_PORT, WEB_CLIENTS connections at once. */
#ifndef BRINGUP_WEB
#define BRINGUP_WEB 0
#endif
/* 1: on the board (2026-12-08) the ISM43362 refused a second server on
 * the web's port ("[TCP SVR] Could not create TCP socket") while one
 * already had it, so a second client slot only retried a refused listen. */
#ifndef WEB_CLIENTS
#define WEB_CLIENTS 1
#endif
/* Requests a web connection serves before it is closed. 1: with one client
 * a browser's kept-alive connection (the page asks for its values every
 * few seconds) kept a second device out (the board, 2026-12-08). */
#ifndef WEB_REQUESTS_PER_CONNECTION
#define WEB_REQUESTS_PER_CONNECTION 1
#endif
/* The web HMI's TCP port. Port 80 works on the board (2026-12-08); it once
 * seemed not to, but that was the time client's P5=0 stopping the server. */
#ifndef WEB_PORT
#define WEB_PORT 80
#endif
/* How long the ISM43362 may take to answer a command before it is reset
 * (the driver's default is 2000 ms). 10 s on the board (2026-12-08) showed the
 * module frozen, READY low with no rise, not slow; the slowest real answer
 * seen was C0's 2.9 s, which has its own limit (joinTimeoutMs). */
#ifndef WIFI_CMD_TIMEOUT_MS
#define WIFI_CMD_TIMEOUT_MS 3000
#endif
/* 1: the module's answers to the socket commands (P0..P8, and P? and MR
 * when they change) in the log, the first 60 of them; for chasing the
 * module's socket behaviour. Off since the web server works on the board. */
#ifndef WIFI_SOCKET_TAP
#define WIFI_SOCKET_TAP 0
#endif

/* The serial terminal (console.cpp; CMake's TERMINAL_SHELL, on with LittleFS
 * and the web HMI): xShell with logins on USART1, the log in a ring of
 * CONSOLE_LOG_LINES lines read with `log`. */
#ifndef BRINGUP_SHELL
#define BRINGUP_SHELL 0
#endif
#ifndef CONSOLE_LOG_LINES
#define CONSOLE_LOG_LINES 32
#endif

/* Echo clients served at once. The module has four sockets: with the web
 * HMI's two, one echo client and one spare. 0 turns the echo service off
 * (on the board, 2026-12-08, port 7 accepted while port 80 never did: to
 * see whether the module serves one TCP server at a time). */
#ifndef WIFI_ECHO_CLIENTS
#if BRINGUP_WEB
#define WIFI_ECHO_CLIENTS 0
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

/* The time of day (clock.cpp): the RTC on the LSE, set from the Date header
 * of an HTTP answer from TIME_URL (plain HTTP; any server with a clock sends
 * one: RFC 9110). Google's generate_204 answers with no body. A date before
 * TIME_MIN_UTC (2026-01-01) is refused as wrong. Again every TIME_SYNC_MS,
 * every TIME_RETRY_MS until the first. Not in the AWS build. */
#ifndef TIME_URL
#define TIME_URL "http://www.google.com/generate_204"
#endif
#ifndef TIME_MIN_UTC
#define TIME_MIN_UTC 1767225600u
#endif
#ifndef TIME_SYNC_MS
#define TIME_SYNC_MS (6u * 3600u * 1000u)
#endif
#ifndef TIME_RETRY_MS
#define TIME_RETRY_MS 60000u
#endif

/* The board's HTS221 and LPS22HB on I2C2 (sensors.cpp): their drivers run
 * every SENSOR_POLL_MS; a reading older than SENSOR_STALE_MS counts as none. */
#ifndef SENSOR_POLL_MS
#define SENSOR_POLL_MS 10u
#endif
#ifndef SENSOR_STALE_MS
#define SENSOR_STALE_MS 5000u
#endif

/* The data log (datalog.cpp, with LittleFS: CMake's BRINGUP_LOG, on with
 * LITTLEFS_DIR): a record every LOG_PERIOD_MS into a CSV file a day under
 * /www/log on the QSPI flash, LOG_FLUSH_RECORDS records an append (or the
 * oldest LOG_FLUSH_MS old). Days are UTC + LOG_DAY_OFFSET_S. Files go,
 * oldest first, when less than LOG_MIN_FREE_KB is free. */
#ifndef BRINGUP_LOG
#define BRINGUP_LOG 0
#endif
#ifndef LOG_PERIOD_MS
#define LOG_PERIOD_MS 60000u
#endif
#ifndef LOG_FLUSH_RECORDS
#define LOG_FLUSH_RECORDS 10u
#endif
#ifndef LOG_FLUSH_MS
#define LOG_FLUSH_MS 600000u
#endif
#ifndef LOG_DAY_OFFSET_S
#define LOG_DAY_OFFSET_S 0
#endif
#ifndef LOG_MIN_FREE_KB
#define LOG_MIN_FREE_KB 512u
#endif

/* How often the statistics lines are logged, ms. With the console a minute:
 * its log keeps CONSOLE_LOG_LINES lines, and ten lines every 10 s pushed
 * everything else out of `log` within half a minute (seen on the board). */
#ifndef STATS_PERIOD_MS
#if BRINGUP_SHELL
#define STATS_PERIOD_MS 60000
#else
#define STATS_PERIOD_MS 10000
#endif
#endif

#endif /* BRINGUP_CONFIG_H */
