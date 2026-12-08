/*
 * wifisetup.h — the bring-up's Wi-Fi as the shell sees it (iDisplay's
 * iWifiSetup): the stored network (/etc/wifi on LittleFS, iNetTransport's
 * WifiSettings in a LittleFsBlob), scans, joins and leaves, run by a thread
 * of its own because xWifi's calls wait for the module.
 */
#ifndef BRINGUP_WIFISETUP_H
#define BRINGUP_WIFISETUP_H

#include "iWifiSetup.h"

class xWifi;
namespace eswifi { class Ism43362; }

// The setup, there from the start (the shell may save a network before the
// module is up); nullptr without LittleFS.
idisplay::iWifiSetup *wifisetup();

// Reads the stored network's SSID (flash mounted first). Then the thread.
void wifisetup_init();

// The module is up: joins the stored network, or WIFI_SSID from config.h
// when nothing is stored (and it was set), or none.
void wifisetup_attach(xWifi &wifi, eswifi::Ism43362 &chip);

#endif
