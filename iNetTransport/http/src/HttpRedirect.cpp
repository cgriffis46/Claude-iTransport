#include "HttpRedirect.h"
#include <cstdio>
#include <cstring>

void HttpsRedirect::handler(const HttpRequest& req, HttpResponse& res, void* self) {
    const HttpsRedirect& me = *static_cast<const HttpsRedirect*>(self);
    char host[96];
    const char* h = me.host_ ? me.host_ : req.header("Host");
    if (h == nullptr || *h == 0) {
        res.status(400).send("text/plain", "Host needed");
        return;
    }
    // Without the port it came in on; an IPv6 literal keeps its brackets.
    size_t n = std::strlen(h);
    const char* colon = std::strrchr(h, ':');
    if (colon && (h[0] != '[' || colon > std::strchr(h, ']'))) n = static_cast<size_t>(colon - h);
    if (n >= sizeof host) {
        res.status(400).send("text/plain", "Host too long");
        return;
    }
    std::memcpy(host, h, n);
    host[n] = 0;
    // It must fit HttpResponse's header space: a target too long for it
    // goes to the site's root instead.
    char location[200];
    const char* target = req.target();
    if (target[0] != '/') target = "/";   // an absolute-form or * target: the site's root
    char port[8] = "";
    if (me.port_ != 443) std::snprintf(port, sizeof port, ":%u", me.port_);
    const int len = std::snprintf(location, sizeof location, "https://%s%s%s", host, port, target);
    if (len < 0 || static_cast<size_t>(len) >= sizeof location) {
        std::snprintf(location, sizeof location, "https://%s%s/", host, port);
    }
    res.status(301).header("Location", location);
    res.send("text/plain", "Moved to HTTPS");
}

namespace {

bool sameNoCase(const char* a, const char* b) {
    for (; *a && *b; ++a, ++b) {
        char x = *a, y = *b;
        if (x >= 'A' && x <= 'Z') x = static_cast<char>(x - 'A' + 'a');
        if (y >= 'A' && y <= 'Z') y = static_cast<char>(y - 'A' + 'a');
        if (x != y) return false;
    }
    return *a == *b;
}

// "a.b.c.d", each 0..255 without leading zeros' ambiguity mattering here.
bool isIpv4(const char* h) {
    int parts = 0, digits = 0, value = 0;
    for (const char* p = h;; ++p) {
        if (*p >= '0' && *p <= '9') {
            value = value * 10 + (*p - '0');
            if (++digits > 3 || value > 255) return false;
        } else if (*p == '.' || *p == 0) {
            if (digits == 0) return false;
            ++parts;
            digits = value = 0;
            if (*p == 0) break;
        } else {
            return false;
        }
    }
    return parts == 4;
}

}  // namespace

bool CaptiveRedirect::isOwnHost(const char* h) const {
    if (h == nullptr || *h == 0) return false;
    if (isIpv4(h)) return true;
    const size_t n = std::strlen(h);
    if (n > 6 && sameNoCase(h + n - 6, ".local")) return true;
    for (size_t i = 0; i < nameCount_; ++i) {
        if (names_[i] && sameNoCase(h, names_[i])) return true;
    }
    return false;
}

void CaptiveRedirect::handler(const HttpRequest& req, HttpResponse& res, void* self) {
    const CaptiveRedirect& me = *static_cast<const CaptiveRedirect*>(self);
    const char* h = req.header("Host");
    char host[96] = "";
    if (h != nullptr) {
        size_t n = std::strlen(h);
        const char* colon = std::strrchr(h, ':');
        if (colon && h[0] != '[') n = static_cast<size_t>(colon - h);
        if (n < sizeof host) {
            std::memcpy(host, h, n);
            host[n] = 0;
        }
    }
    if (!me.active() || me.isOwnHost(host)) {
        HttpsRedirect toHttps(me.port_);
        HttpsRedirect::handler(req, res, &toHttps);
        return;
    }
    char body[256];
    std::snprintf(body, sizeof body,
                  "<!doctype html><title>Sign in</title><p><a href=\"%s\">Set up this device</a></p>\n", me.portal_);
    res.status(302).header("Location", me.portal_).header("Cache-Control", "no-store");
    res.send("text/html; charset=utf-8", body);
}
