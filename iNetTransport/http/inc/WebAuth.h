#pragma once
#include <cstddef>
#include <cstdint>
#include "HttpConnection.h"
#include "iLock.h"
#include "PasswordCheck.h"
#include "UserTable.h"

// Roles, lowest first: each can do what those below it can.
enum class WebRole : uint8_t { None = 0, Viewer = 1, Operator = 2, Admin = 3 };

// A web user. The password is never kept, only its PBKDF2-HMAC-SHA256
// hash (tools/web_user.py makes these entries):
//   {"ann", WebRole::Operator, 20000, {salt...}, {hash...}}
struct WebUser {
    const char* name;
    WebRole     role;
    uint32_t    iterations;
    uint8_t     salt[16];
    uint8_t     hash[32];
};

// Logins and sessions for a web server:
//
//   POST /api/login    {"user":"ann","password":"..."} (or a form) ->
//                      200 {"user":"ann","role":"operator","csrf":"..."} and a
//                      session cookie; 401 wrong; 429 too many tries (Retry-After)
//   POST /api/logout   ends the session
//   GET  /api/session  who is logged in, and the CSRF token; 401 if no one
//
// A handler that needs a login asks require(). For anything that changes
// state, the request must also carry the session's CSRF token in an
// X-CSRF-Token header, and an Origin header, if any, must be this
// server's own.
//
// The session cookie is 32 random bytes: HttpOnly (page scripts can't read
// it), SameSite=Strict (other sites' pages can't send it), and Secure over
// HTTPS. By default a login is refused unless it came over HTTPS
// (Config::requireSecure), as a password sent in the clear can be read by
// anyone on the network.
//
// Sessions end after idleTimeoutMs without use, after maxSessionMs in
// all, or at logout. When kMaxSessions are open, a new login replaces the
// one used least recently. After maxFailures wrong passwords in a row, a
// user is locked out for lockoutMs, doubling with each further failure up
// to maxLockoutMs. A login for an unknown name costs as much as a wrong
// password, so names can't be found by timing.
//
// Thread-safe through Config::lock: the server calls it from each
// client's thread. The password check (slow by design) runs outside the
// lock.
//
// Users: Config::users at construction (compiled in), and setUsers() at
// run time (from storage, after a password change, a first admin made on
// a setup page). WebAuth keeps its own copy, so the caller's array need
// not outlive either call. setUsers() ends every session and forgets
// failed logins (a session refers to a user by position), and a login
// whose password was being checked while the users changed is refused.
// With no users, logins answer 503 ("not set up"), so a device can tell
// that it needs a first admin (hasUsers()).
//
// Or the device's one user table (iAuth's auth::UserTable, Config::table),
// shared with the serial terminal's xShell, so one admin works on both.
// Then WebAuth keeps no copy: a login is checked against the table with
// iAuth's PasswordCheck (the PBKDF2 without any lock, so logins hash in
// parallel; the table's lock only to copy the entry and to finish; verify
// isn't used; refused if that user's entry changed meanwhile), and a session
// keeps its user's name and the first 8 bytes of their hash. Each request
// looks again when the table has changed: a user removed, or given a new
// password, loses their sessions; a new role takes effect at once. Other
// users' sessions carry on (setUsers() is refused). Failed-login counts
// are forgotten when the table changes. Locks: WebAuth's own, then the
// table's (Config::tableLock, the one xShell's xShellAuth::lock takes),
// never the other way round, and never the same non-recursive mutex.
class WebAuth {
public:
    static constexpr uint8_t kMaxSessions = 8;
    static constexpr uint8_t kMaxUsers = 16;
    static constexpr size_t  kTokenBytes = 32;
    static constexpr size_t  kCsrfBytes = 16;
    static constexpr size_t  kMaxName = 31;
    static constexpr size_t  kMaxPassword = 127;

    typedef iLock Lock;
    typedef bool (*RandomFn)(uint8_t* out, size_t len, void* ctx);          // cryptographic quality
    typedef uint32_t (*ClockFn)(void* ctx);                                 // a ms counter
    typedef bool (*VerifyFn)(const WebUser& user, const char* password, void* ctx);   // tls/WebPassword: PBKDF2

    struct Config {
        const WebUser* users = nullptr;     // copied; see setUsers()
        size_t         userCount = 0;       // up to kMaxUsers
        VerifyFn       verify = nullptr;
        void*          verifyCtx = nullptr;
        RandomFn       random = nullptr;
        void*          randomCtx = nullptr;
        ClockFn        now = nullptr;
        void*          nowCtx = nullptr;
        Lock*          lock = nullptr;
        uint32_t       idleTimeoutMs = 15u * 60u * 1000u;
        uint32_t       maxSessionMs = 8u * 3600u * 1000u;
        uint8_t        maxFailures = 5;
        uint32_t       lockoutMs = 60u * 1000u;
        uint32_t       maxLockoutMs = 15u * 60u * 1000u;
        bool           requireSecure = true;   // logins over HTTPS only
        // The shared table (see above); users/userCount/verify unused then.
        const auth::UserTable* table = nullptr;
        Lock*          tableLock = nullptr;
        uint32_t       checkStep = 1000;       // PBKDF2 iterations a step (no lock held)
    };

    struct Identity {
        char    user[kMaxName + 1];
        WebRole role;
        char    csrf[2 * kCsrfBytes + 1];
    };

    WebAuth() : WebAuth(Config()) {}
    explicit WebAuth(const Config& cfg);

    // Adds the three routes to an xHttpServer or HttpRoutes.
    template <typename Server>
    bool attach(Server& server) {
        return server.on(HttpMethod::Post, "/api/login", login, this) &&
               server.on(HttpMethod::Post, "/api/logout", logout, this) &&
               server.on(HttpMethod::Get, "/api/session", session, this);
    }

    // For a handler: true if the request's session has at least role (and,
    // when changesState, the CSRF token and a matching Origin). Otherwise
    // it answers 401 or 403 itself and returns false. who: the user.
    bool require(const HttpRequest& req, HttpResponse& res, WebRole role, bool changesState,
                 Identity* who = nullptr);
    // The request's user, if it has a live session; no answer is sent.
    bool identify(const HttpRequest& req, Identity& who);

    static void login(const HttpRequest& req, HttpResponse& res, void* self);
    static void logout(const HttpRequest& req, HttpResponse& res, void* self);
    static void session(const HttpRequest& req, HttpResponse& res, void* self);

    static const char* roleName(WebRole r);
    size_t sessions();   // open now

    // Replaces every user (copied), ends every session, clears lockouts.
    // false, and nothing changed: more than kMaxUsers, a name empty, over
    // kMaxName or given twice, or a role of None. (The same rules at
    // construction: Config::users breaking one gives no users at all.)
    bool   setUsers(const WebUser* users, size_t count);
    size_t userCount();
    bool   hasUsers() { return userCount() != 0; }
    // Ends every session (a password changed elsewhere, a factory reset).
    void   endSessions();

private:
    struct Session {
        bool     used;
        uint8_t  token[kTokenBytes];
        char     csrf[2 * kCsrfBytes + 1];
        char     name[kMaxName + 1];
        WebRole  role;
        uint8_t  stamp[8];       // the user's hash, first bytes (the table only)
        uint32_t tableGen;       // the table's generation when last looked at
        uint32_t created, lastUsed;
    };
    struct Failures {
        uint8_t  count;
        uint32_t until;   // locked until this ms (when count >= maxFailures)
    };
    struct Entry {        // a WebUser with its name kept here
        char     name[kMaxName + 1];
        WebRole  role;
        uint32_t iterations;
        uint8_t  salt[16];
        uint8_t  hash[32];
    };
    static bool valid(const WebUser* users, size_t count);
    void        copyLocked(const WebUser* users, size_t count);

    bool     shared() const { return cfg_.table != nullptr; }
    void     tlock() const { if (cfg_.tableLock) cfg_.tableLock->lock(); }
    void     tunlock() const { if (cfg_.tableLock) cfg_.tableLock->unlock(); }
    bool     refreshLocked(Session& s);
    void     lock() { if (cfg_.lock) cfg_.lock->lock(); }
    void     unlock() { if (cfg_.lock) cfg_.lock->unlock(); }
    uint32_t now() const { return cfg_.now ? cfg_.now(cfg_.nowCtx) : 0; }
    int      findLocked(const uint8_t* token, uint32_t nowMs);   // -1: none
    void     expireLocked(uint32_t nowMs);
    int      userIndexLocked(const char* name) const;
    bool     cookieToken(const HttpRequest& req, uint8_t* token) const;
    bool     originOk(const HttpRequest& req) const;

    Config   cfg_;
    Session  sessions_[kMaxSessions] = {};
    Failures failures_[kMaxUsers] = {};
    Entry    users_[kMaxUsers] = {};
    size_t   userCount_ = 0;
    uint32_t generation_ = 0;   // moves on with every setUsers()
    uint32_t tableGen_ = 0;     // the shared table's generation failures_ belong to
};

static_assert(static_cast<int>(WebRole::Admin) == static_cast<int>(auth::Role::Admin) &&
              static_cast<int>(WebRole::Operator) == static_cast<int>(auth::Role::Operator) &&
              static_cast<int>(WebRole::Viewer) == static_cast<int>(auth::Role::Viewer),
              "WebRole and auth::Role share their values");
