#pragma once
#include <atomic>
#include <cstddef>
#include <cstdint>
#include "HttpConnection.h"

// Sends every request on to HTTPS: run it on a plain server on port 80,
// beside the HTTPS one, so a browser typing the board's address ends up
// on the secure site.
//
//     static HttpsRedirect toHttps(443);
//     plain.get("/*", HttpsRedirect::handler, &toHttps);
//
// 301 to https://<host><target>, where host is the request's Host
// (without its port) unless one is given, and the port is added unless
// it is 443.
class HttpsRedirect {
public:
    explicit HttpsRedirect(uint16_t httpsPort = 443, const char* host = nullptr) : port_(httpsPort), host_(host) {}
    static void handler(const HttpRequest& req, HttpResponse& res, void* self);

private:
    uint16_t    port_;
    const char* host_;
};

// Port 80 of a device with a captive portal (a setup access point with
// CaptiveDns answering every name with the device's address):
//
//     static CaptiveRedirect portal("https://192.168.4.1/setup", ownNames, 2);
//     plain.get("/*", CaptiveRedirect::handler, &portal);
//     plain.post("/*", CaptiveRedirect::handler, &portal);
//     portal.setActive(true);      // while the access point is up
//
// A request for the device itself (the Host an IPv4 address, a ".local"
// name, or one of ownNames, any port, any case) goes on to the same place
// over HTTPS, as HttpsRedirect does (301). Any other Host only reaches the
// device because CaptiveDns sent it: a phone's or laptop's check for a
// captive portal (connectivitycheck.gstatic.com/generate_204,
// captive.apple.com/hotspot-detect.html, www.msftconnecttest.com/
// connecttest.txt...) or a page the user tried to open. While active,
// that gets a 302 to the portal page instead, uncached, with a short HTML
// body linking it: the check fails as it should (no 204, no "Success"), and
// the system offers the sign-in page. While not active (the access point
// down), everything is treated as the device's own.
//
// Some systems' sign-in sheets don't take a self-signed certificate well;
// a user can always open the portal address in a browser (general
// knowledge of how those sheets behave, not checked on each system here).
class CaptiveRedirect {
public:
    CaptiveRedirect(const char* portalUrl, const char* const* ownNames = nullptr, size_t ownCount = 0,
                    uint16_t httpsPort = 443)
        : portal_(portalUrl), names_(ownNames), nameCount_(ownCount), port_(httpsPort) {}

    void setActive(bool on) { active_.store(on, std::memory_order_relaxed); }
    bool active() const { return active_.load(std::memory_order_relaxed); }

    // The Host (without its port) names this device. Public for tests.
    bool isOwnHost(const char* hostNoPort) const;

    static void handler(const HttpRequest& req, HttpResponse& res, void* self);

private:
    const char*        portal_;
    const char* const* names_;
    size_t             nameCount_;
    uint16_t           port_;
    std::atomic<bool>  active_{false};
};
