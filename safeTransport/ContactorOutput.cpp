#include "ContactorOutput.h"
#include "SafeInterlock.h"

ContactorOutput::ContactorOutput(SafeOutput& coil1, SafeOutput& coil2, const Safe& mirror1,
                                 const Safe& mirror2, const Config& config)
    : coil1_(coil1), coil2_(coil2), mirror1_(mirror1), mirror2_(mirror2), config_(config) {
    drive(false);   // a known state whatever the pins powered up in
}

bool ContactorOutput::mirrorClosed(int i) const {
    return SafeInterlock::isFullySafe(i == 1 ? mirror1_ : mirror2_);
}

void ContactorOutput::drive(bool on) {
    coil1_.setDesiredState(on);
    coil2_.setDesiredState(on);
    setSafe1State(on);
    setSafe2State(on);
}

void ContactorOutput::setDesiredState(bool on) {
    desired_ = on;
    if (!on) {
        // Ungated: off at once, whatever state it was in.
        if (energized()) {
            drive(false);
            state_    = State::DroppingOut;
            stampDue_ = true;
        }
        return;
    }
    energizeIfAllowed();
}

bool ContactorOutput::send() {
    const bool on = energized();
    coil1_.setDesiredState(on);
    coil2_.setDesiredState(on);
    const bool ok1 = coil1_.send();
    const bool ok2 = coil2_.send();
    return ok1 && ok2;
}

// Only from Off: the mirrors have been seen closed since the last
// command, and must still be closed now.
void ContactorOutput::energizeIfAllowed() {
    if (!desired_ || state_ != State::Off) return;
    if (!mirrorClosed(1) || !mirrorClosed(2)) return;   // poll() faults this
    drive(true);
    state_    = State::PickingUp;
    stampDue_ = true;
}

void ContactorOutput::trip(Fault fault, uint8_t mask) {
    drive(false);
    state_     = State::Faulted;
    fault_     = fault;
    faultMask_ = mask;
    ++faultCount_;
}

void ContactorOutput::poll(uint32_t nowTicks) {
    if (stampDue_) {
        phaseStart_ = nowTicks;
        stampDue_   = false;
    }
    const bool    c1      = mirrorClosed(1);
    const bool    c2      = mirrorClosed(2);
    const uint8_t open    = static_cast<uint8_t>((c1 ? 0 : 1) | (c2 ? 0 : 2));
    const uint8_t closed  = static_cast<uint8_t>((c1 ? 1 : 0) | (c2 ? 2 : 0));
    const uint32_t inPhase = nowTicks - phaseStart_;

    switch (state_) {
    case State::DroppingOut:
        if (open == 0) {
            state_ = State::Off;   // both let go: no need to wait the whole window
        } else if (inPhase >= config_.dropOutTicks) {
            trip(Fault::Welded, open);
            return;
        }
        break;
    case State::Off:
        if (open != 0) {
            trip(Fault::UnexpectedPull, open);
            return;
        }
        break;
    case State::PickingUp:
        if (closed == 0) {
            state_ = State::On;
        } else if (inPhase >= config_.pickUpTicks) {
            trip(Fault::NoPickUp, closed);
            return;
        }
        break;
    case State::On:
        if (closed != 0) {
            trip(Fault::UnexpectedDrop, closed);
            return;
        }
        break;
    case State::Faulted:
        return;
    }
    energizeIfAllowed();
}

bool ContactorOutput::reset() {
    if (state_ != State::Faulted) return true;
    if (!mirrorClosed(1) || !mirrorClosed(2)) return false;
    fault_     = Fault::None;
    faultMask_ = 0;
    state_     = State::Off;
    energizeIfAllowed();
    return true;
}
