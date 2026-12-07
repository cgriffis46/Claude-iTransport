#pragma once
#include <stddef.h>
#include <stdint.h>
#include "AuthUser.h"
#include "Pbkdf2.h"
#include "UserTable.h"

namespace auth {

// One login checked a step at a time:
//
//   check.begin(table, name, password);      // copies what it needs
//   while (!check.step(table, 256)) {...}
//   if (check.ok()) { check.name(), check.role() }
//
// An unknown name is hashed against a made-up user with the default
// iterations, so it costs as much as a wrong password and names can't be
// found by timing (as WebAuth). The hash is compared in constant time. A
// table changed (generation()) between begin() and the end is a refusal,
// so a password just changed or a user just removed can't log in on the
// old entry. The password is wiped as soon as the hash has started.
class PasswordCheck {
public:
    enum class State : uint8_t { Idle, Working, Ok, Refused };

    void begin(const UserTable& table, const char* name, const char* password);
    // true when finished (Ok or Refused).
    bool step(const UserTable& table, uint32_t maxIterations);

    State state() const { return state_; }
    bool ok() const { return state_ == State::Ok; }
    const char* name() const { return user_.name; }
    Role role() const { return state_ == State::Ok ? user_.role : Role::None; }
    void clear();
    ~PasswordCheck() { clear(); }

private:
    User     user_ = {};
    Pbkdf2   h_;
    uint32_t generation_ = 0;
    bool     known_ = false;
    State    state_ = State::Idle;
};

// Wrong passwords: after maxFailures in a row, refused for lockoutMs,
// doubling with each further failure up to maxLockoutMs (as WebAuth).
// Times are a ms counter; differences are signed, so it wraps.
class Lockout {
public:
    struct Config {
        uint8_t  maxFailures = 3;
        uint32_t lockoutMs = 30000;
        uint32_t maxLockoutMs = 15u * 60u * 1000u;
    };

    Lockout() {}
    explicit Lockout(const Config& c) : cfg_(c) {}

    bool locked(uint32_t nowMs) const { return until_ && (int32_t)(until_ - nowMs) > 0; }
    uint32_t remainingMs(uint32_t nowMs) const { return locked(nowMs) ? until_ - nowMs : 0; }
    void failed(uint32_t nowMs);
    void succeeded() { failures_ = 0; until_ = 0; }
    uint16_t failures() const { return failures_; }

private:
    Config   cfg_;
    uint16_t failures_ = 0;
    uint32_t until_ = 0;   // 0: not locked (a lock that ends exactly at 0 is moved to 1)
};

}  // namespace auth
