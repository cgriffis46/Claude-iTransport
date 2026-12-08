// Host test for WebAuth on the device's shared user table (iAuth's
// auth::UserTable, the one xShell logs in against): logins checked with
// iAuth's PBKDF2 a step at a time, sessions that follow the table (a user
// removed or given a new password loses them, a new role counts at once),
// the lockout, a change during a check, the lock order, and threads
// changing the table while others log in (for TSan).
//
//   g++ -std=c++14 -Wall -Wextra -pthread -Iinc -I../inc -I../../iAuth/inc -I../../iRadio/crypto/inc test/WebAuthTable_test.cpp src/*.cpp ../../iAuth/src/*.cpp -o WebAuthTable_test
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <mutex>
#include <string>
#include <thread>
#include <vector>
#include "HttpConnection.h"
#include "HttpJson.h"
#include "HttpLexer.h"
#include "WebAuth.h"

static int g_failures = 0;
static void check(bool ok, const char* what) {
    std::printf("  %s  %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) ++g_failures;
}
static bool has(const std::string& s, const std::string& part) { return s.find(part) != std::string::npos; }

static std::atomic<uint32_t> g_now{1000};
static uint32_t clockFn(void*) { return g_now; }
static std::mutex g_randMutex;
static bool randomFn(uint8_t* out, size_t n, void*) {
    std::lock_guard<std::mutex> g(g_randMutex);
    for (size_t i = 0; i < n; ++i) out[i] = static_cast<uint8_t>(std::rand());
    return true;
}

// The two locks, watching the order: the table's may be taken under
// WebAuth's, never WebAuth's under the table's.
static thread_local bool t_authHeld = false, t_tableHeld = false;
static std::atomic<int> g_badOrder{0}, g_tableLocks{0};
static void (*g_onTableLock)() = nullptr;   // runs as the table's lock is taken (once)
struct AuthLock : WebAuth::Lock {
    std::mutex m;
    void lock() override { if (t_tableHeld) ++g_badOrder; m.lock(); t_authHeld = true; }
    void unlock() override { t_authHeld = false; m.unlock(); }
};
struct TableLock : WebAuth::Lock {
    std::recursive_mutex m;   // the test's own changes take it too
    int countdown = -1;       // g_onTableLock fires when this reaches 0
    bool before = false;      // ... before the lock is taken (it may start a login on another thread)
    std::chrono::steady_clock::time_point since;
    std::atomic<long long> maxHeldUs{0};
    void lock() override {
        const bool fire = countdown > 0 && --countdown == 0 && g_onTableLock;
        if (fire && before) g_onTableLock();
        m.lock();
        t_tableHeld = true;
        ++g_tableLocks;
        since = std::chrono::steady_clock::now();
        if (fire && !before) g_onTableLock();
    }
    void unlock() override {
        const long long us =
            std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - since).count();
        if (us > maxHeldUs) maxHeldUs = us;
        t_tableHeld = false;
        m.unlock();
    }
};

struct Out : HttpOutput {
    std::string data;
    bool write(const void* d, size_t n) override { data.append(static_cast<const char*>(d), n); return true; }
};
struct Sink : HttpTokenSink {
    std::deque<HttpToken> q;
    bool put(const HttpToken& t) override { q.push_back(t); return true; }
};
struct Web {
    HttpRoutes& routes;
    uint8_t arena[2048];
    Out out;
    HttpConnection conn{routes, arena, sizeof arena, out};
    HttpLexer lx;
    Sink sink;
    explicit Web(HttpRoutes& r) : routes(r) { conn.setSecure(true); }
    std::string request(const std::string& method, const std::string& target, const std::string& headers = "",
                        const std::string& body = "") {
        out.data.clear();
        conn.reset();
        lx.reset();
        std::string req = method + " " + target + " HTTP/1.1\r\nHost: plc\r\n" + headers;
        if (!body.empty() || method == "POST") req += "Content-Length: " + std::to_string(body.size()) + "\r\n";
        req += "\r\n" + body;
        lx.feed(reinterpret_cast<const uint8_t*>(req.data()), req.size(), sink);
        while (!sink.q.empty()) { conn.onToken(sink.q.front()); sink.q.pop_front(); }
        return out.data;
    }
};
static const char kForm[] = "Content-Type: application/x-www-form-urlencoded\r\n";
static std::string cookieOf(const std::string& r) {
    const size_t at = r.find("\r\nSet-Cookie: ");
    if (at == std::string::npos) return "";
    const size_t v = at + 14;
    return r.substr(v, r.find(';', v) - v);
}
static std::string csrfOf(const std::string& r) {
    const size_t at = r.find("\r\n\r\n");
    const std::string b = at == std::string::npos ? "" : r.substr(at + 4);
    char csrf[40];
    return HttpJson::string(b.data(), b.size(), "csrf", csrf, sizeof csrf) ? csrf : "";
}

static WebAuth* g_auth = nullptr;
static std::atomic<int> g_changedRetries{0}, g_wrongRetries{0};
static void setpoint(const HttpRequest& req, HttpResponse& res, void*) {
    WebAuth::Identity who;
    if (!g_auth->require(req, res, WebRole::Operator, true, &who)) return;
    res.send("text/plain", (std::string("set by ") + who.user).c_str());
}

static auth::User mk(const char* name, auth::Role role, const char* pw, uint32_t it = auth::kMinIterations) {
    auth::User u;
    auth::makeUser(name, role, pw, it, randomFn, nullptr, u);
    return u;
}

struct Session { std::string cookie, csrf; };

int main() {
    std::srand(5);
    auth::UserTable table;
    AuthLock alock;
    TableLock tlock;
    table.add(mk("root", auth::Role::Admin, "rootpass1"));
    table.add(mk("ann", auth::Role::Operator, "annpass12"));
    table.add(mk("vic", auth::Role::Viewer, "vicpass12"));

    WebAuth::Config c;
    c.table = &table;
    c.tableLock = &tlock;
    c.random = randomFn;
    c.now = clockFn;
    c.lock = &alock;
    c.checkStep = 250;
    WebAuth auth(c);
    g_auth = &auth;
    HttpRoutes routes;
    auth.attach(routes);
    routes.on(HttpMethod::Post, "/api/setpoint", setpoint, nullptr);
    Web web(routes);
    auto login = [&](const char* u, const char* p) {
        return web.request("POST", "/api/login", kForm, std::string("user=") + u + "&password=" + p);
    };
    auto session = [&](const std::string& r) { return Session{cookieOf(r), csrfOf(r)}; };
    auto setp = [&](const Session& s) {
        return web.request("POST", "/api/setpoint", "Cookie: " + s.cookie + "\r\nX-CSRF-Token: " + s.csrf + "\r\n");
    };
    auto whoami = [&](const Session& s) { return web.request("GET", "/api/session", "Cookie: " + s.cookie + "\r\n"); };

    std::printf("logins against the shared table\n");
    {
        check(auth.hasUsers() && auth.userCount() == 3, "the table's users");
        const auth::User extra = mk("x", auth::Role::Viewer, "xpass1234");
        WebUser wu{};
        wu.name = "x";
        wu.role = WebRole::Viewer;
        check(!auth.setUsers(&wu, 1) && auth.userCount() == 3, "setUsers() refused: the table is the only source");
        (void)extra;
        std::string r = login("ann", "annpass12");
        check(has(r, "200 OK") && has(r, "\"user\":\"ann\",\"role\":\"operator\"") && !cookieOf(r).empty(),
              "the right password: a session as the table's role");
        const Session ann = session(r);
        check(has(setp(ann), "set by ann"), "the session works");
        check(has(login("ann", "annpass13"), "401"), "a wrong password: 401");
        check(has(login("nobody", "annpass12"), "401"), "an unknown name: 401");
        check(has(login("ann", ""), "401"), "an empty password: 401");
        check(g_badOrder == 0, "the lock order held");

        // The hashing holds no lock: a login takes the table's lock a few
        // times, however many iterations, the same for an unknown name.
        table.add(mk("tim", auth::Role::Viewer, "timpass12", auth::kDefaultIterations));
        int before = g_tableLocks;
        tlock.maxHeldUs = 0;
        const auto t0 = std::chrono::steady_clock::now();
        login("tim", "wrongpass");
        const long long loginUs =
            std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - t0).count();
        check(tlock.maxHeldUs * 10 < loginUs, "and the table's lock is held for a small part of the login");
        const int known = g_tableLocks - before;
        before = g_tableLocks;
        login("nobody2", "wrongpass");
        const int unknown = g_tableLocks - before;
        check(known <= 6 && (known > unknown ? known - unknown : unknown - known) <= 1,
              "20000 iterations with the table's lock taken a few times: the hash isn't under it");
        table.remove("tim");
    }

    std::printf("sessions follow the table\n");
    {
        Session ann = session(login("ann", "annpass12"));
        Session vic = session(login("vic", "vicpass12"));
        check(has(setp(vic), "403"), "a viewer can't set");
        auth::User v = *table.find("vic");
        v.role = auth::Role::Operator;
        table.replace(v);
        check(has(setp(vic), "set by vic") && has(whoami(vic), "\"role\":\"operator\""),
              "promoted in the table (same password): the session goes on with the new role");
        table.add(mk("bob", auth::Role::Viewer, "bobpass12"));
        check(has(setp(ann), "set by ann"), "another user added: other sessions untouched");
        table.replace(mk("ann", auth::Role::Operator, "annnewpw1"));
        check(has(setp(ann), "401") && has(whoami(ann), "401"), "a new password (the terminal's passwd): the session ended");
        check(has(login("ann", "annpass12"), "401") && has(login("ann", "annnewpw1"), "200"), "the old one refused, the new one works");
        table.remove("vic");
        check(has(setp(vic), "401"), "removed from the table: the session ended");
        check(has(login("vic", "vicpass12"), "401"), "and no login");
        v.role = auth::Role::Viewer;
        table.add(v);
        check(has(setp(vic), "401"), "added back with the same hash: the ended session stays ended");
        Session v2 = session(login("vic", "vicpass12"));
        check(has(whoami(v2), "\"role\":\"viewer\""), "a fresh login works");
        check(g_badOrder == 0, "the lock order held");
    }

    std::printf("lockout and changes during a check\n");
    {
        for (int i = 0; i < 5; ++i) login("bob", "wrongpass");
        std::string r = login("bob", "bobpass12");
        check(has(r, "429") && has(r, "Retry-After: 60"), "5 wrong: locked out");
        table.add(mk("cat", auth::Role::Viewer, "catpass12"));
        check(has(login("bob", "bobpass12"), "200"), "the table changed (a user added): the counts forgotten");
        // A password changed while a right one is being checked.
        static auth::UserTable* s_table = &table;
        g_onTableLock = [] { s_table->replace(mk("bob", auth::Role::Viewer, "bobpass99")); };
        tlock.countdown = 3;
        r = login("bob", "bobpass12");
        tlock.countdown = -1;
        g_onTableLock = nullptr;
        check(has(r, "401") && has(r, "users changed") && cookieOf(r).empty(),
              "the user changed mid-check: refused (log in again), no session");
        check(has(login("bob", "bobpass99"), "200"), "then the new password works");
        table.clear();
        check(!auth.hasUsers() && has(login("bob", "bobpass99"), "503"), "an empty table: logins not set up");
        table.add(mk("root", auth::Role::Admin, "rootpass1"));
        table.add(mk("ann", auth::Role::Operator, "annpass12"));
    }

    // A login whose check straddles a change, with another login (on another
    // thread) between the change and its end: that one moves the counts on to
    // the new table, where the first login's index can name someone else.
    std::printf("counts kept to the right user across a change and another login\n");
    {
        table.add(mk("dan", auth::Role::Viewer, "danpass12"));
        table.add(mk("eve", auth::Role::Viewer, "evepass12"));   // root ann dan eve
        static HttpRoutes* s_routes = &routes;
        static auth::UserTable* s_table = &table;
        g_onTableLock = [] {
            s_table->remove("ann");                                  // root dan eve: eve has dan's old index
            std::thread other([] {
                Web w(*s_routes);
                auto in = [&](const char* u, const char* p) {
                    return w.request("POST", "/api/login", kForm, std::string("user=") + u + "&password=" + p);
                };
                in("root", "rootpass1");                             // the counts now belong to the new table
                for (int i = 0; i < 3; ++i) in("eve", "wrongpass");  // eve 3
            });
            other.join();
        };
        tlock.before = true;
        tlock.countdown = 3;   // hasUsers(), begin(), then finish(): the change comes during the hash
        std::string r = login("dan", "danpass12");
        check(has(r, "200"), "dan's check straddled the change: dan unchanged, logged in");
        login("eve", "wrongpass");                                   // eve 4
        login("eve", "wrongpass");                                   // eve 5 (2 if dan's login reset her count)
        check(has(login("eve", "evepass12"), "429"), "eve's count wasn't reset by dan's login: locked out");

        // ann back in front (root ann dan eve; the counts start again), and
        // the same with a wrong password: dan's failure, at his old index,
        // must not be charged to eve.
        auth::UserTable again;
        again.add(*table.find("root"));
        again.add(mk("ann", auth::Role::Operator, "annpass12"));
        again.add(*table.find("dan"));
        again.add(*table.find("eve"));
        table.clear();
        for (size_t i = 0; i < again.size(); ++i) table.add(again.at(i));
        tlock.countdown = 3;
        r = login("dan", "wrongpw12");                               // the hook: eve 3
        check(has(r, "401"), "dan's wrong password across the change: 401");
        login("eve", "wrongpass");                                   // eve 4 (5 if dan's was charged to her)
        check(has(login("eve", "evepass12"), "200"), "dan's failure wasn't charged to eve");
        table.add(mk("ann", auth::Role::Operator, "annpass12"));     // the hook removed her again
        tlock.countdown = -1;
        tlock.before = false;
        g_onTableLock = nullptr;
        check(g_badOrder == 0, "the lock order held");
    }

    std::printf("threads\n");
    {
        g_now += 1000;
        std::atomic<int> ok{0}, bad{0};
        std::atomic<bool> stop{false};
        std::atomic<int> changes{0};
        std::thread changer([&] {
            for (int i = 0; !stop; ++i) {
                const auth::User u = mk("tmp", auth::Role::Viewer, "tmppass12");
                tlock.lock();
                if (i % 2) table.add(u);
                else table.remove("tmp");
                tlock.unlock();
                ++changes;
                std::this_thread::sleep_for(std::chrono::milliseconds(3));
            }
        });
        std::vector<std::thread> ts;
        for (int t = 0; t < 6; ++t) {
            ts.emplace_back([&] {
                Web mine(routes);
                for (int i = 0; i < 60; ++i) {
                    std::string r;
                    for (int tries = 0; tries < 50; ++tries) {   // "users changed": try again, as a page would
                        r = mine.request("POST", "/api/login", kForm, "user=ann&password=annpass12");
                        if (has(r, "users changed")) ++g_changedRetries;
                        else if (has(r, "wrong user")) ++g_wrongRetries;
                        if (!has(r, "users changed") && !has(r, "wrong user")) break;
                    }
                    const std::string ck = cookieOf(r), tok = csrfOf(r);
                    const std::string s = mine.request("POST", "/api/setpoint", "Cookie: " + ck + "\r\nX-CSRF-Token: " + tok + "\r\n");
                    mine.request("POST", "/api/logout", "Cookie: " + ck + "\r\n");
                    if (has(s, "set by ann")) ++ok;
                    else { ++bad; if (bad == 1) std::printf("    %s\n    %s\n", r.substr(0, 200).c_str(), s.substr(0, 120).c_str()); }
                }
            });
        }
        for (auto& t : ts) t.join();
        stop = true;
        changer.join();
        std::printf("    %d changes; retries: %d users changed, %d wrong\n", (int)changes, (int)g_changedRetries, (int)g_wrongRetries);
        check(ok == 360 && bad == 0 && changes > 10, "6 threads logging in while another changes the table: all served");
        check(g_badOrder == 0, "the lock order held throughout");
    }

    std::printf("%s\n", g_failures ? "FAILED" : "all passed");
    return g_failures ? 1 : 0;
}
