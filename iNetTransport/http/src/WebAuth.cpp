#include "WebAuth.h"
#include <cstdio>
#include <cstring>
#include "HttpJson.h"

namespace {

const char kHex[] = "0123456789abcdef";

void toHex(const uint8_t* in, size_t n, char* out) {
    for (size_t i = 0; i < n; ++i) {
        out[2 * i] = kHex[in[i] >> 4];
        out[2 * i + 1] = kHex[in[i] & 15];
    }
    out[2 * n] = 0;
}

int hexDigit(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    return -1;
}

// Equal, taking the same time however early they differ.
bool sameBytes(const void* a, const void* b, size_t n) {
    const uint8_t* x = static_cast<const uint8_t*>(a);
    const uint8_t* y = static_cast<const uint8_t*>(b);
    uint8_t d = 0;
    for (size_t i = 0; i < n; ++i) d |= static_cast<uint8_t>(x[i] ^ y[i]);
    return d == 0;
}

void jsonError(HttpResponse& res, uint16_t status, const char* message) {
    char body[96];
    std::snprintf(body, sizeof body, "{\"error\":\"%s\"}", message);
    res.status(status).header("Cache-Control", "no-store");
    res.send("application/json", body);
}

bool isJson(const HttpRequest& req) {
    const char* t = req.header("Content-Type");
    return t != nullptr && std::strncmp(t, "application/json", 16) == 0;
}

// A field from a JSON body or a form.
bool field(const HttpRequest& req, const char* name, char* out, size_t cap) {
    if (isJson(req)) {
        return HttpJson::string(reinterpret_cast<const char*>(req.body()), req.bodyLength(), name, out, cap);
    }
    return req.param(name, out, cap);
}

}  // namespace

WebAuth::WebAuth(const Config& cfg) : cfg_(cfg) {
    if (cfg_.maxFailures == 0) cfg_.maxFailures = 1;
    const size_t n = cfg_.userCount > kMaxUsers ? kMaxUsers : cfg_.userCount;
    if (cfg_.users != nullptr && valid(cfg_.users, n)) copyLocked(cfg_.users, n);
    cfg_.users = nullptr;   // from here on the copy is the table
    cfg_.userCount = 0;
}

bool WebAuth::valid(const WebUser* users, size_t count) {
    if (count > kMaxUsers || (count > 0 && users == nullptr)) return false;
    for (size_t i = 0; i < count; ++i) {
        const char* n = users[i].name;
        if (n == nullptr || n[0] == 0 || std::strlen(n) > kMaxName) return false;
        if (users[i].role == WebRole::None) return false;
        for (size_t j = 0; j < i; ++j) {
            if (std::strcmp(users[j].name, n) == 0) return false;
        }
    }
    return true;
}

void WebAuth::copyLocked(const WebUser* users, size_t count) {
    std::memset(users_, 0, sizeof users_);
    for (size_t i = 0; i < count; ++i) {
        Entry& e = users_[i];
        std::memcpy(e.name, users[i].name, std::strlen(users[i].name) + 1);
        e.role = users[i].role;
        e.iterations = users[i].iterations;
        std::memcpy(e.salt, users[i].salt, sizeof e.salt);
        std::memcpy(e.hash, users[i].hash, sizeof e.hash);
    }
    userCount_ = count;
}

bool WebAuth::setUsers(const WebUser* users, size_t count) {
    if (shared() || !valid(users, count)) return false;
    lock();
    copyLocked(users, count);
    ++generation_;
    std::memset(sessions_, 0, sizeof sessions_);
    std::memset(failures_, 0, sizeof failures_);
    unlock();
    return true;
}

size_t WebAuth::userCount() {
    if (shared()) {
        tlock();
        const size_t n = cfg_.table->size();
        tunlock();
        return n;
    }
    lock();
    const size_t n = userCount_;
    unlock();
    return n;
}

// A session's user as the shared table has them now (WebAuth's lock held;
// the table's taken here). false: removed or given a new password, and the
// session is ended.
bool WebAuth::refreshLocked(Session& s) {
    if (!shared()) return true;
    tlock();
    const uint32_t gen = cfg_.table->generation();
    bool ok = true;
    if (gen != s.tableGen) {
        const auth::User* u = cfg_.table->find(s.name);
        ok = u != nullptr && sameBytes(u->hash, s.stamp, sizeof s.stamp);
        if (ok) {
            s.role = static_cast<WebRole>(u->role);
            s.tableGen = gen;
        }
    }
    tunlock();
    if (!ok) std::memset(&s, 0, sizeof s);
    return ok;
}

void WebAuth::endSessions() {
    lock();
    std::memset(sessions_, 0, sizeof sessions_);
    unlock();
}

const char* WebAuth::roleName(WebRole r) {
    switch (r) {
    case WebRole::Viewer:   return "viewer";
    case WebRole::Operator: return "operator";
    case WebRole::Admin:    return "admin";
    default:                return "none";
    }
}

int WebAuth::userIndexLocked(const char* name) const {
    for (size_t i = 0; i < userCount_; ++i) {
        if (std::strcmp(users_[i].name, name) == 0) return static_cast<int>(i);
    }
    return -1;
}

size_t WebAuth::sessions() {
    lock();
    expireLocked(now());
    size_t n = 0;
    for (const Session& s : sessions_) n += s.used ? 1 : 0;
    unlock();
    return n;
}

void WebAuth::expireLocked(uint32_t nowMs) {
    for (Session& s : sessions_) {
        if (s.used && (nowMs - s.lastUsed >= cfg_.idleTimeoutMs || nowMs - s.created >= cfg_.maxSessionMs)) {
            std::memset(&s, 0, sizeof s);
        }
    }
}

// Compares with every session, so the time doesn't tell which matched.
int WebAuth::findLocked(const uint8_t* token, uint32_t nowMs) {
    expireLocked(nowMs);
    int found = -1;
    for (int i = 0; i < kMaxSessions; ++i) {
        const bool same = sameBytes(sessions_[i].token, token, kTokenBytes);
        if (sessions_[i].used && same) found = i;
    }
    return found;
}

// "sid=<64 hex>" from the Cookie header.
bool WebAuth::cookieToken(const HttpRequest& req, uint8_t* token) const {
    const char* c = req.header("Cookie");
    if (c == nullptr) return false;
    for (const char* p = c; (p = std::strstr(p, "sid=")) != nullptr; p += 4) {
        if (p != c && p[-1] != ' ' && p[-1] != ';') continue;   // "xsid=" is another cookie
        const char* v = p + 4;
        bool ok = true;
        for (size_t i = 0; i < kTokenBytes && ok; ++i) {
            const int hi = hexDigit(v[2 * i]), lo = hi < 0 ? -1 : hexDigit(v[2 * i + 1]);
            ok = hi >= 0 && lo >= 0;
            if (ok) token[i] = static_cast<uint8_t>(hi * 16 + lo);
        }
        if (ok && (v[2 * kTokenBytes] == 0 || v[2 * kTokenBytes] == ';' || v[2 * kTokenBytes] == ' ')) return true;
    }
    return false;
}

// An Origin header, when the browser sends one, must be this server.
bool WebAuth::originOk(const HttpRequest& req) const {
    const char* origin = req.header("Origin");
    if (origin == nullptr) return true;
    const char* host = req.header("Host");
    if (host == nullptr) return false;
    const char* scheme = req.secure() ? "https://" : "http://";
    const size_t n = std::strlen(scheme);
    return std::strncmp(origin, scheme, n) == 0 && std::strcmp(origin + n, host) == 0;
}

bool WebAuth::identify(const HttpRequest& req, Identity& who) {
    uint8_t token[kTokenBytes];
    if (!cookieToken(req, token)) return false;
    const uint32_t t = now();
    lock();
    int i = findLocked(token, t);
    if (i >= 0 && !refreshLocked(sessions_[i])) i = -1;
    if (i >= 0) {
        Session& s = sessions_[i];
        s.lastUsed = t;
        std::memcpy(who.user, s.name, sizeof who.user);
        who.role = s.role;
        std::memcpy(who.csrf, s.csrf, sizeof who.csrf);
    }
    unlock();
    return i >= 0;
}

bool WebAuth::require(const HttpRequest& req, HttpResponse& res, WebRole role, bool changesState, Identity* who) {
    Identity me;
    if (!identify(req, me)) {
        jsonError(res, 401, "login required");
        return false;
    }
    if (static_cast<uint8_t>(me.role) < static_cast<uint8_t>(role)) {
        jsonError(res, 403, "not allowed");
        return false;
    }
    if (changesState) {
        const char* csrf = req.header("X-CSRF-Token");
        if (csrf == nullptr || std::strlen(csrf) != 2 * kCsrfBytes || !sameBytes(csrf, me.csrf, 2 * kCsrfBytes)) {
            jsonError(res, 403, "missing or wrong CSRF token");
            return false;
        }
        if (!originOk(req)) {
            jsonError(res, 403, "cross-origin request");
            return false;
        }
    }
    if (who) *who = me;
    return true;
}

void WebAuth::login(const HttpRequest& req, HttpResponse& res, void* self) {
    WebAuth& a = *static_cast<WebAuth*>(self);
    if (a.cfg_.requireSecure && !req.secure()) return jsonError(res, 403, "log in over https");
    if (!a.originOk(req)) return jsonError(res, 403, "cross-origin request");
    if ((!a.shared() && a.cfg_.verify == nullptr) || a.cfg_.random == nullptr || !a.hasUsers()) {
        return jsonError(res, 503, "logins are not set up");
    }
    char name[kMaxName + 1], password[kMaxPassword + 1];
    if (!field(req, "user", name, sizeof name) || !field(req, "password", password, sizeof password)) {
        std::memset(password, 0, sizeof password);
        return jsonError(res, 400, "user and password needed");
    }

    // The user, copied under the lock (the table may change while the
    // password is checked). An unknown name is checked against a stand-in
    // (the first user, or iAuth's made-up one), so it takes as long, and
    // always fails.
    uint32_t t = a.now();
    auth::PasswordCheck check;
    Entry e;
    std::memset(&e, 0, sizeof e);
    a.lock();
    int u = -1;
    size_t n = 0;
    uint32_t gen = 0;
    if (a.shared()) {
        a.tlock();
        gen = a.cfg_.table->generation();
        if (gen != a.tableGen_) {                 // a changed table: old counts mean nothing
            std::memset(a.failures_, 0, sizeof a.failures_);
            a.tableGen_ = gen;
        }
        n = a.cfg_.table->size();
        for (uint8_t i = 0; i < n; ++i)
            if (std::strcmp(a.cfg_.table->at(i).name, name) == 0) u = i;
        check.begin(*a.cfg_.table, name, password);
        a.tunlock();
    } else {
        u = a.userIndexLocked(name);
        n = a.userCount_;
        e = a.users_[u >= 0 ? u : 0];
        gen = a.generation_;
    }
    const Failures f = u >= 0 ? a.failures_[u] : Failures{0, 0};
    a.unlock();
    if (n == 0) {
        std::memset(password, 0, sizeof password);
        return jsonError(res, 503, "logins are not set up");
    }

    // Locked out? (An unknown name is never locked: nothing to count against.)
    if (u >= 0) {
        if (f.count >= a.cfg_.maxFailures && static_cast<int32_t>(f.until - t) > 0) {
            char wait[12];
            std::snprintf(wait, sizeof wait, "%lu", static_cast<unsigned long>((f.until - t + 999) / 1000));
            res.header("Retry-After", wait);
            std::memset(password, 0, sizeof password);
            return jsonError(res, 429, "too many failed logins: try again later");
        }
    }

    // The slow part, outside WebAuth's lock.
    bool ok = false, changed = false, moved = false;
    WebRole role = WebRole::None;
    uint8_t stamp[8] = {};
    if (a.shared()) {
        std::memset(password, 0, sizeof password);       // check has what it needs
        while (!check.hash(a.cfg_.checkStep ? a.cfg_.checkStep : 1)) {}   // no lock: logins hash in parallel
        a.tlock();
        check.finish(*a.cfg_.table);
        const auth::User* cu = check.ok() ? a.cfg_.table->find(check.name()) : nullptr;
        if (cu) std::memcpy(stamp, cu->hash, sizeof stamp);
        moved = a.cfg_.table->generation() != gen;   // u may name someone else now
        gen = a.cfg_.table->generation();          // the table the session starts from
        a.tunlock();
        ok = cu != nullptr;
        changed = check.changed();
        role = static_cast<WebRole>(check.role());
        std::memcpy(e.name, name, sizeof e.name);
        check.clear();
    } else {
        WebUser wu;
        wu.name = e.name;
        wu.role = e.role;
        wu.iterations = e.iterations;
        std::memcpy(wu.salt, e.salt, sizeof wu.salt);
        std::memcpy(wu.hash, e.hash, sizeof wu.hash);
        ok = a.cfg_.verify(wu, password, a.cfg_.verifyCtx) && u >= 0;
        std::memset(password, 0, sizeof password);
        std::memset(&wu, 0, sizeof wu);
        role = e.role;
    }
    std::memset(&e.hash, 0, sizeof e.hash);
    std::memset(&e.salt, 0, sizeof e.salt);
    t = a.now();

    if (!ok) {
        if (changed) return jsonError(res, 401, "users changed: log in again");
        if (u >= 0 && !moved) {
            a.lock();
            if (a.shared()) {
                a.tlock();
                changed = a.cfg_.table->generation() != gen;
                a.tunlock();
            } else {
                changed = a.generation_ != gen;
            }
            if (changed) {   // the users changed meanwhile: nothing to count against
                a.unlock();
                return jsonError(res, 401, "wrong user or password");
            }
            Failures& f = a.failures_[u];
            if (f.count < 255) ++f.count;
            if (f.count >= a.cfg_.maxFailures) {
                uint32_t lock = a.cfg_.lockoutMs;
                for (uint8_t i = a.cfg_.maxFailures; i < f.count && lock < a.cfg_.maxLockoutMs; ++i) lock *= 2;
                if (lock > a.cfg_.maxLockoutMs) lock = a.cfg_.maxLockoutMs;
                f.until = t + lock;
            }
            a.unlock();
        }
        return jsonError(res, 401, "wrong user or password");
    }

    Session s;
    std::memset(&s, 0, sizeof s);
    uint8_t csrf[kCsrfBytes];
    if (!a.cfg_.random(s.token, kTokenBytes, a.cfg_.randomCtx) || !a.cfg_.random(csrf, kCsrfBytes, a.cfg_.randomCtx)) {
        return jsonError(res, 503, "no random numbers");
    }
    toHex(csrf, kCsrfBytes, s.csrf);
    s.used = true;
    std::memcpy(s.name, e.name, sizeof s.name);
    s.role = role;
    std::memcpy(s.stamp, stamp, sizeof s.stamp);
    s.tableGen = gen;
    s.created = s.lastUsed = t;

    a.lock();
    // (With the shared table, a change since finish() is caught by the
    // session's next request: its tableGen is the generation seen then.)
    if (!a.shared() && a.generation_ != gen) {
        a.unlock();
        return jsonError(res, 401, "users changed: log in again");
    }
    if (a.shared()) {
        // Found again by name: u is an index into the table the login began
        // on, and another login may have moved the counts on to a newer one.
        // (Counts from an older table are cleared by the next login anyway.)
        a.tlock();
        int now = -1;
        const size_t count = a.cfg_.table->size();
        for (size_t i = 0; i < count; ++i)
            if (std::strcmp(a.cfg_.table->at(i).name, s.name) == 0) now = static_cast<int>(i);
        a.tunlock();
        if (now >= 0) a.failures_[now] = Failures{0, 0};
    } else {
        a.failures_[u] = Failures{0, 0};
    }
    a.expireLocked(t);
    // A free slot, else the session unused for longest.
    int slot = 0;
    for (int i = 0; i < kMaxSessions; ++i) {
        if (!a.sessions_[i].used) { slot = i; break; }
        if (t - a.sessions_[i].lastUsed > t - a.sessions_[slot].lastUsed) slot = i;
    }
    a.sessions_[slot] = s;
    a.unlock();

    char cookie[2 * kTokenBytes + 96];
    char token[2 * kTokenBytes + 1];
    toHex(s.token, kTokenBytes, token);
    std::snprintf(cookie, sizeof cookie, "sid=%s; Path=/; HttpOnly; SameSite=Strict; Max-Age=%lu%s", token,
                  static_cast<unsigned long>(a.cfg_.maxSessionMs / 1000), req.secure() ? "; Secure" : "");
    char body[160];
    std::snprintf(body, sizeof body, "{\"user\":\"%s\",\"role\":\"%s\",\"csrf\":\"%s\"}", s.name,
                  roleName(role), s.csrf);
    std::memset(&s, 0, sizeof s);
    res.header("Set-Cookie", cookie).header("Cache-Control", "no-store");
    res.send("application/json", body);
}

void WebAuth::logout(const HttpRequest& req, HttpResponse& res, void* self) {
    WebAuth& a = *static_cast<WebAuth*>(self);
    uint8_t token[kTokenBytes];
    if (a.cookieToken(req, token)) {
        a.lock();
        const int i = a.findLocked(token, a.now());
        if (i >= 0) std::memset(&a.sessions_[i], 0, sizeof a.sessions_[i]);
        a.unlock();
    }
    res.header("Set-Cookie", req.secure() ? "sid=; Path=/; HttpOnly; SameSite=Strict; Max-Age=0; Secure"
                                          : "sid=; Path=/; HttpOnly; SameSite=Strict; Max-Age=0");
    res.header("Cache-Control", "no-store");
    res.send("application/json", "{}");
}

void WebAuth::session(const HttpRequest& req, HttpResponse& res, void* self) {
    WebAuth& a = *static_cast<WebAuth*>(self);
    Identity who;
    if (!a.identify(req, who)) return jsonError(res, 401, "not logged in");
    char body[160];
    std::snprintf(body, sizeof body, "{\"user\":\"%s\",\"role\":\"%s\",\"csrf\":\"%s\"}", who.user, roleName(who.role),
                  who.csrf);
    res.header("Cache-Control", "no-store");
    res.send("application/json", body);
}
