#pragma once
#include <cstdint>
#include "SafeOutput.h"

// The panel's safety contactors, with their feedback monitored: a
// SafeOutput that drives two contactors in series (K1, K2) and reads
// back each one's mirror contact, so a welded contactor, one that
// doesn't pull in, or one that drops out or pulls in by itself is
// caught and latched.
//
// Wiring this assumes (the zone controller on the F207):
//   GPIO -> optical isolator -> relay -> contactor coil, one per
//   contactor (coil1, coil2: SafeOutputs, true = energize). Off is safe
//   all the way: opto dark, relay open, coil off, contacts open.
//   Mirror contact (normally closed, mechanically linked to the main
//   contacts: closed only while the main contacts are open) ->
//   optical isolator -> GPIO (mirror1, mirror2: Safes, true = mirror
//   closed = that contactor is open). Wire the mirrors so a broken wire
//   or a dead opto reads "open" (false): that looks like a contactor
//   that won't let go, so it faults and blocks the start, which is the
//   safe way to fail.
// Mirror contacts and external device monitoring (EDM) are general
// knowledge (IEC 60947-4-1 Annex F, ISO 13849); the standards were not
// checked here. The pick-up and drop-out times come from the
// contactor's datasheet (tens of ms is typical, also general
// knowledge); the defaults are placeholders.
//
// What it checks (all in poll(), every tick):
//   - Before energizing: both mirrors closed (both contactors really
//     open). If not, it doesn't energize; while off and settled a
//     mirror reading open is a fault (UnexpectedPull: welded, forced,
//     or a broken feedback wire).
//   - After energizing: within pickUpTicks both mirrors must open
//     (NoPickUp otherwise: a dead relay, opto or coil).
//   - While on: a mirror closing is a contactor dropping out on its own
//     (UnexpectedDrop: coil supply lost). The other coil is switched
//     off too and it latches, so the machine can't restart by itself
//     when the supply comes back.
//   - After de-energizing: within dropOutTicks both mirrors must close
//     (Welded otherwise). The other contactor still opens the circuit;
//     that is what the second one is for.
// Any fault switches both coils off at once and latches. reset() clears
// it only while both mirrors show both contactors open; then, if the
// safety decision upstream (the SafeDevice) is still "on", it energizes
// again. reset() is the explicit action principle 5 asks for; give it
// the same reset button as the SafeDevice, at the machine.
//
// Switching off is immediate, in setDesiredState(false). Switching on
// waits for the checks above. A change of command is timed from the
// next poll(), so the pick-up and drop-out windows can be up to a tick
// longer than configured.
//
// Starting up: the coils are driven off at construction, and the first
// dropOutTicks are a drop-out window (an MCU reset while the contactors
// were on), so it doesn't fault while they let go.
//
// A machine with one contactor passes the same coil and mirror twice;
// then this can't tell the two apart, as LightCurtain's single-input
// case. Safe1/Safe2 are true while that coil is commanded on and there
// is no fault.
class ContactorOutput : public SafeOutput {
public:
    struct Config {
        uint32_t pickUpTicks  = 50;   // placeholder: the contactor's pick-up time plus margin
        uint32_t dropOutTicks = 50;   // placeholder: its drop-out time plus margin
    };

    enum class Fault : uint8_t {
        None,
        NoPickUp,         // commanded on, its mirror didn't open in time
        Welded,           // commanded off, its mirror didn't close in time
        UnexpectedDrop,   // on and settled, its mirror closed
        UnexpectedPull,   // off and settled, its mirror opened
    };

    enum class State : uint8_t {
        DroppingOut,   // commanded off, waiting dropOutTicks for the mirrors
        Off,           // off, mirrors confirmed closed
        PickingUp,     // commanded on, waiting pickUpTicks for the mirrors
        On,            // on, mirrors confirmed open
        Faulted,       // coils off, latched until reset()
    };

    // All four must outlive this. The coils are driven off here.
    ContactorOutput(SafeOutput& coil1, SafeOutput& coil2, const Safe& mirror1, const Safe& mirror2,
                    const Config& config);
    ContactorOutput(SafeOutput& coil1, SafeOutput& coil2, const Safe& mirror1, const Safe& mirror2)
        : ContactorOutput(coil1, coil2, mirror1, mirror2, Config()) {}

    // true: energize when the checks allow; false: de-energize now.
    void setDesiredState(bool on) override;
    // Drives the coils again to what is commanded now.
    bool send() override;

    // Call every tick: checks the mirrors against the command.
    void poll(uint32_t nowTicks);

    // Clears a fault if both mirrors show both contactors open now.
    // Returns whether it is clear.
    bool reset();

    State    state() const { return state_; }
    Fault    fault() const { return fault_; }
    // Which contactor faulted: 1, 2, or 3 for both.
    uint8_t  faultedContactors() const { return faultMask_; }
    uint32_t faultCount() const { return faultCount_; }
    bool     energized() const { return state_ == State::PickingUp || state_ == State::On; }

private:
    void drive(bool on);
    void energizeIfAllowed();
    void trip(Fault fault, uint8_t mask);
    bool mirrorClosed(int i) const;

    SafeOutput& coil1_;
    SafeOutput& coil2_;
    const Safe& mirror1_;
    const Safe& mirror2_;
    Config      config_;

    bool     desired_ = false;
    State    state_ = State::DroppingOut;
    bool     stampDue_ = true;     // time the current phase from the next poll()
    uint32_t phaseStart_ = 0;
    Fault    fault_ = Fault::None;
    uint8_t  faultMask_ = 0;
    uint32_t faultCount_ = 0;
};
