#include "WifiProvisioner.h"

void WifiProvisioner::begin(uint32_t nowMs, bool haveCredentials, bool buttonDown) {
    started_ = true;
    begun_ = nowMs;
    creds_ = haveCredentials;
    staUp_ = false;
    setup_ = waitAddress_ = false;
    holding_ = buttonDown;
    setupDone_ = resetDone_ = false;
    pressAt_ = nowMs;
    clients_ = 0;
    update();
}

void WifiProvisioner::button(bool down, uint32_t nowMs) {
    if (!started_) return;
    if (down) {
        if (holding_) return;
        // Only a press that starts inside the window after power-up.
        if (static_cast<uint32_t>(nowMs - begun_) > cfg_.gestureWindowMs) return;
        holding_ = true;
        setupDone_ = resetDone_ = false;
        pressAt_ = nowMs;
        poll(nowMs);
    } else {
        if (!holding_) return;
        poll(nowMs);         // a hold that reached a threshold just now still counts
        holding_ = false;
    }
}

void WifiProvisioner::credentials(bool have, uint32_t nowMs) {
    if (!started_) return;
    creds_ = have;
    // Saved during a setup window, or into the no-credentials AP: the
    // window (re)starts when the station has its address.
    if (have && apOn()) {
        waitAddress_ = true;
        if (!setup_) {
            setup_ = true;           // the no-credentials AP becomes a timed one
            setupStart_ = nowMs;
        }
        // Wait for the address as long as the cap allows: a station that
        // never connects still closes it then.
        setupEnd_ = setupStart_ + cfg_.maxSetupMs;
        if (staUp_) stationUp(true, nowMs);
    }
    if (!have) {
        setup_ = waitAddress_ = false;   // the AP stays open, untimed
    }
    update();
}

void WifiProvisioner::stationUp(bool up, uint32_t nowMs) {
    if (!started_) return;
    staUp_ = up;
    if (up && waitAddress_ && setup_) {
        waitAddress_ = false;
        const uint32_t end = nowMs + cfg_.setupMs;
        const uint32_t cap = setupStart_ + cfg_.maxSetupMs;
        setupEnd_ = static_cast<int32_t>(end - cap) > 0 ? cap : end;
    }
    update();
}

void WifiProvisioner::apClients(uint8_t count, uint32_t nowMs) {
    clients_ = count;
    poll(nowMs);
}

void WifiProvisioner::openSetup(uint32_t nowMs) {
    if (!setup_) {
        setupStart_ = nowMs;
        ++stats_.setups;
    }
    setup_ = true;
    waitAddress_ = false;
    const uint32_t end = nowMs + cfg_.setupMs;
    const uint32_t cap = setupStart_ + cfg_.maxSetupMs;
    setupEnd_ = static_cast<int32_t>(end - cap) > 0 ? cap : end;
}

void WifiProvisioner::poll(uint32_t nowMs) {
    if (!started_) return;
    if (holding_) {
        const uint32_t held = nowMs - pressAt_;
        if (!setupDone_ && held >= cfg_.setupHoldMs) {
            setupDone_ = true;
            openSetup(nowMs);
        }
        if (!resetDone_ && held >= cfg_.resetHoldMs) {
            resetDone_ = true;
            reset_ = true;
            ++stats_.resets;
        }
    }
    if (setup_ && reached(nowMs, setupEnd_)) {
        const uint32_t cap = setupStart_ + cfg_.maxSetupMs;
        if (clients_ > 0 && !reached(nowMs, cap) && !waitAddress_) {
            const uint32_t end = nowMs + cfg_.setupMs;
            setupEnd_ = static_cast<int32_t>(end - cap) > 0 ? cap : end;
            ++stats_.extended;
        } else {
            setup_ = waitAddress_ = false;
        }
    }
    update();
}

uint32_t WifiProvisioner::nextWakeMs(uint32_t nowMs) const {
    uint32_t next = 0xFFFFFFFFu;
    if (holding_) {
        const uint32_t held = nowMs - pressAt_;
        if (!setupDone_) next = held >= cfg_.setupHoldMs ? 0 : cfg_.setupHoldMs - held;
        else if (!resetDone_) next = held >= cfg_.resetHoldMs ? 0 : cfg_.resetHoldMs - held;
    }
    if (setup_) {
        const uint32_t left = reached(nowMs, setupEnd_) ? 0 : setupEnd_ - nowMs;
        if (left < next) next = left;
    }
    return next;
}

uint32_t WifiProvisioner::setupLeftMs(uint32_t nowMs) const {
    if (!setup_ || reached(nowMs, setupEnd_)) return 0;
    return setupEnd_ - nowMs;
}

void WifiProvisioner::update() {
    Mode m;
    if (!creds_) m = Mode::AccessPoint;
    else if (setup_) m = Mode::Both;
    else m = Mode::Station;
    if (m != mode_) {
        mode_ = m;
        changed_ = true;
    }
}

bool provision::makePassword(char* out, size_t cap, size_t chars, bool (*random)(uint8_t*, size_t, void*), void* ctx) {
    if (out == nullptr || cap == 0) return false;
    out[0] = 0;
    if (random == nullptr || chars < 8 || chars > 63 || cap < chars + 1) return false;
    const size_t n = sizeof kPasswordAlphabet - 1;          // 56
    const unsigned limit = static_cast<unsigned>(256 / n * n);   // 224: below it, every letter as likely
    size_t have = 0;
    uint8_t buf[16];
    for (int rounds = 0; have < chars && rounds < 64; ++rounds) {
        if (!random(buf, sizeof buf, ctx)) {
            out[0] = 0;
            return false;
        }
        for (size_t i = 0; i < sizeof buf && have < chars; ++i) {
            if (buf[i] < limit) out[have++] = kPasswordAlphabet[buf[i] % n];
        }
    }
    for (size_t i = 0; i < sizeof buf; ++i) buf[i] = 0;
    if (have < chars) {           // a generator that keeps giving 224..255: broken
        out[0] = 0;
        return false;
    }
    out[chars] = 0;
    return true;
}
