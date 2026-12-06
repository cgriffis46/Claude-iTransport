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

/* Echo clients served at once. The module has four sockets. */
#ifndef WIFI_ECHO_CLIENTS
#define WIFI_ECHO_CLIENTS 3
#endif

/* How often the statistics line is logged, ms. */
#ifndef STATS_PERIOD_MS
#define STATS_PERIOD_MS 10000
#endif

#endif /* BRINGUP_CONFIG_H */
