/*
 * config.h — what the bring-up firmware brings up. Every setting can
 * also be given to CMake, e.g. -DBRINGUP_WIFI=ON -DWIFI_SSID=home. Each
 * project's CMakeLists.txt passes BRINGUP_ETH/WIFI/WINC, so the defaults
 * below are only for a build that doesn't.
 */
#ifndef BRINGUP_CONFIG_H
#define BRINGUP_CONFIG_H

/* W5500 Ethernet on SPI1. */
#ifndef BRINGUP_ETH
#define BRINGUP_ETH 1
#endif

/* ATWINC1500 Wi-Fi on SPI1, in the W5500's place. */
#ifndef BRINGUP_WINC
#define BRINGUP_WINC 0
#endif
/* Its SPI clock: 80 MHz / 8 = 10 MHz (the module takes up to 48 MHz;
 * Arduino's WiFi101 runs it at 12 MHz). */
#ifndef WINC_SPI_PRESCALER
#define WINC_SPI_PRESCALER SPI_BAUDRATEPRESCALER_8
#endif

/* The SSD1306 OLED and LPS35HW on I2C1 (PA9/PA10), with the HMI. */
#ifndef BRINGUP_HMI
#define BRINGUP_HMI 0
#endif
/* I2C1's TIMINGR at an 80 MHz PCLK1: 100 kHz. 0x00702991 for 400 kHz. */
#ifndef I2C1_TIMING
#define I2C1_TIMING 0x10909CEC
#endif

/* ESP-AT Wi-Fi on USART1. */
#ifndef BRINGUP_WIFI
#define BRINGUP_WIFI 0
#endif
/* The network and passphrase, for either Wi-Fi module: -DWIFI_SSID/-DWIFI_PASS,
 * or Core/Inc/wifi_secrets.h (git-ignored; copy wifi_secrets.h.example), which
 * keeps them out of the repository and out of CubeIDE's .cproject. */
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
#ifndef ESP_BAUD
#define ESP_BAUD 115200
#endif

/* Ethernet address: DHCP, or this static one. */
#ifndef ETH_DHCP
#define ETH_DHCP 1
#endif
#ifndef ETH_STATIC_IP
#define ETH_STATIC_IP 192, 168, 1, 50
#endif
#ifndef ETH_STATIC_GW
#define ETH_STATIC_GW 192, 168, 1, 1
#endif
#ifndef ETH_STATIC_MASK
#define ETH_STATIC_MASK 255, 255, 255, 0
#endif

/* Fastest SPI1 prescaler to try (80 MHz / 4 = 20 MHz). The probe steps
 * down from here until the W5500 reads back cleanly. */
#ifndef SPI_FASTEST_PRESCALER
#define SPI_FASTEST_PRESCALER SPI_BAUDRATEPRESCALER_4
#endif

/* How often the statistics line is logged, ms. */
#ifndef STATS_PERIOD_MS
#define STATS_PERIOD_MS 10000
#endif

#endif /* BRINGUP_CONFIG_H */
