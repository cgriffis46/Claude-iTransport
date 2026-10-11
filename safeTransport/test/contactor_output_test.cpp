// Host test for ContactorOutput: two simulated contactors with mirror
// contacts, their coils driven through SafeOutputs, and the faults the
// feedback monitoring is there to catch (welded, dead coil, supply lost,
// pulled in by itself, broken feedback wire, stuck mirror).
//
// g++ -std=gnu++14 -fno-exceptions -fno-rtti -Wall -Wextra -I.. -I../../iTransport/itransport/inc contactor_output_test.cpp ../ContactorOutput.cpp ../SafeDevice.cpp -o contactor_output_test
#include <cstdio>
#include "ContactorOutput.h"
#include "EStop.h"
#include "SafeInput.h"
#include "SafeInterlock.h"

static int g_checks = 0, g_failures = 0;
#define CHECK(cond) do { ++g_checks; if (!(cond)) { ++g_failures; \
    std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); } } while (0)

using State = ContactorOutput::State;
using Fault = ContactorOutput::Fault;

// The GPIO -> opto -> relay -> coil chain, as a SafeOutput.
class SimCoil : public SafeOutput {
public:
    bool on = false;
    int  writes = 0;
    void setDesiredState(bool s) override { on = s; ++writes; setSafe1State(s); setSafe2State(s); }
    bool send() override { return true; }
};

// The mirror contact through its opto, as a SafeInput (true = closed).
class SimMirror : public SafeInput {
public:
    void set(bool closed) { setSafe1State(closed); setSafe2State(closed); }
};

// One contactor: pulls in pickUp ticks after its coil is energized,
// lets go dropOut ticks after it isn't.
struct SimContactor {
    SimCoil   coil;
    SimMirror mirror;
    unsigned  pickUp = 3, dropOut = 4;
    bool      mainClosed = false;
    bool      welded = false;        // the main contacts stay closed
    bool      deadCoil = false;      // never pulls in
    bool      supply = true;         // the coil supply
    bool      wireBroken = false;    // the feedback reads open
    bool      mirrorStuckClosed = false;
    unsigned  count = 0;             // ticks the coil has been in its present state

    explicit SimContactor(bool startClosed = false) : mainClosed(startClosed) { update(); }
    void tick() {
        const bool pulling = coil.on && supply && !deadCoil;
        if (pulling != lastPulling_) { count = 0; lastPulling_ = pulling; }
        ++count;
        if (pulling && !mainClosed && count >= pickUp) mainClosed = true;
        if (!pulling && mainClosed && !welded && count >= dropOut) mainClosed = false;
        update();
    }
    void update() { mirror.set(wireBroken ? false : mirrorStuckClosed ? true : !mainClosed); }

private:
    bool lastPulling_ = false;
};

struct Rig {
    SimContactor k1, k2;
    ContactorOutput::Config cfg;
    ContactorOutput out;
    uint32_t now;
    static ContactorOutput::Config makeCfg() {
        ContactorOutput::Config c;
        c.pickUpTicks = 10;
        c.dropOutTicks = 10;
        return c;
    }
    explicit Rig(uint32_t start = 0, bool startClosed = false)
        : k1(startClosed), k2(startClosed), cfg(makeCfg()),
          out(k1.coil, k2.coil, k1.mirror, k2.mirror, cfg), now(start) {}
    void step() { k1.tick(); k2.tick(); out.poll(now); ++now; }
    void steps(int n) { while (n-- > 0) step(); }
    bool mainCircuitClosed() const { return k1.mainClosed && k2.mainClosed; }
};

static void testBootAndNormalCycle() {
    Rig r;
    CHECK(!r.k1.coil.on && !r.k2.coil.on && r.k1.coil.writes == 1);   // driven off at construction
    CHECK(r.out.state() == State::DroppingOut);
    r.step();
    CHECK(r.out.state() == State::Off);       // both mirrors closed: no need to wait
    CHECK(!SafeInterlock::isFullySafe(r.out));

    r.out.setDesiredState(true);
    CHECK(r.k1.coil.on && r.k2.coil.on);      // from Off: at once
    CHECK(r.out.state() == State::PickingUp);
    CHECK(SafeInterlock::isFullySafe(r.out));
    r.steps(5);
    CHECK(r.out.state() == State::On && r.mainCircuitClosed());

    r.out.setDesiredState(false);
    CHECK(!r.k1.coil.on && !r.k2.coil.on);    // off at once, in the call
    CHECK(r.out.state() == State::DroppingOut);
    CHECK(!SafeInterlock::isFullySafe(r.out));
    r.steps(6);
    CHECK(r.out.state() == State::Off && !r.mainCircuitClosed());
    CHECK(r.out.fault() == Fault::None && r.out.faultCount() == 0);

    // Many cycles, no faults.
    for (int i = 0; i < 50; ++i) {
        r.out.setDesiredState(true);
        r.steps(8);
        CHECK(r.out.state() == State::On);
        r.out.setDesiredState(false);
        r.steps(8);
        CHECK(r.out.state() == State::Off);
    }
    CHECK(r.out.faultCount() == 0);
}

static void testWelded() {
    Rig r;
    r.steps(2);
    r.out.setDesiredState(true);
    r.steps(5);
    r.k1.welded = true;
    r.out.setDesiredState(false);
    r.steps(9);
    CHECK(r.out.state() == State::DroppingOut);   // inside the window
    r.steps(2);
    CHECK(r.out.state() == State::Faulted);
    CHECK(r.out.fault() == Fault::Welded && r.out.faultedContactors() == 1);
    CHECK(!r.k2.mainClosed);                      // K2 opened the circuit
    // The machine asks to run again: refused.
    r.out.setDesiredState(true);
    r.steps(20);
    CHECK(!r.k1.coil.on && !r.k2.coil.on);
    CHECK(!r.out.reset());                        // K1 still welded
    // Repaired: reset, and since the upstream decision is "on", it runs.
    r.k1.welded = false;
    r.steps(5);
    CHECK(r.out.reset());
    CHECK(r.k1.coil.on && r.k2.coil.on);
    r.steps(5);
    CHECK(r.out.state() == State::On);
}

static void testDeadCoil() {
    Rig r;
    r.steps(2);
    r.k2.deadCoil = true;                         // relay, opto or coil dead
    r.out.setDesiredState(true);
    r.steps(9);
    CHECK(r.out.state() == State::PickingUp);
    r.steps(2);
    CHECK(r.out.fault() == Fault::NoPickUp && r.out.faultedContactors() == 2);
    CHECK(!r.k1.coil.on && !r.k2.coil.on);
    r.steps(10);
    CHECK(!r.k1.mainClosed);
    CHECK(r.out.reset());                         // both open: reset allowed, tries again
    r.steps(12);
    CHECK(r.out.fault() == Fault::NoPickUp);      // and faults again
    CHECK(r.out.faultCount() == 2);
}

static void testSupplyLost() {
    Rig r;
    r.steps(2);
    r.out.setDesiredState(true);
    r.steps(5);
    CHECK(r.out.state() == State::On);
    r.k1.supply = false;                          // K1's coil supply lost
    r.steps(3);
    CHECK(r.out.state() == State::On);            // still closed until it drops out
    r.steps(2);
    CHECK(r.out.fault() == Fault::UnexpectedDrop && r.out.faultedContactors() == 1);
    CHECK(!r.k1.coil.on && !r.k2.coil.on);        // K2 switched off too
    // The supply comes back: nothing pulls in by itself.
    r.k1.supply = true;
    r.steps(20);
    CHECK(!r.k1.mainClosed && !r.k2.mainClosed);
    CHECK(r.out.reset());
    r.steps(5);
    CHECK(r.out.state() == State::On);
}

static void testUnexpectedPull() {
    Rig r;
    r.steps(2);
    r.k2.mainClosed = true;                       // forced in by hand while off
    r.k2.update();
    r.step();
    CHECK(r.out.fault() == Fault::UnexpectedPull && r.out.faultedContactors() == 2);
    r.out.setDesiredState(true);
    CHECK(!r.k1.coil.on);
}

static void testStartInterlock() {
    // A mirror opens and the start command comes before the next poll():
    // the coils must not be energized on a contactor that isn't open.
    Rig r;
    r.steps(2);
    CHECK(r.out.state() == State::Off);
    r.k1.mainClosed = true;
    r.k1.update();
    r.out.setDesiredState(true);
    CHECK(!r.k1.coil.on && !r.k2.coil.on);
    r.step();
    CHECK(r.out.fault() == Fault::UnexpectedPull);
}

static void testBrokenFeedbackWire() {
    Rig r;
    r.k1.wireBroken = true;                       // reads "open contactor never let go"
    r.k1.update();
    r.steps(12);
    CHECK(r.out.fault() == Fault::Welded && r.out.faultedContactors() == 1);
    r.out.setDesiredState(true);
    r.steps(5);
    CHECK(!r.k1.coil.on && !r.k2.coil.on);        // never starts on a dead feedback
    CHECK(!r.out.reset());
}

static void testMirrorStuckClosed() {
    Rig r;
    r.steps(2);
    r.k1.mirrorStuckClosed = true;                // feedback always says "open"
    r.out.setDesiredState(true);
    r.steps(12);
    CHECK(r.out.fault() == Fault::NoPickUp && r.out.faultedContactors() == 1);
}

static void testRestartWhileContactorsClosed(uint32_t start) {
    // The MCU resets while the contactors are on: they let go within
    // the drop-out window after construction, so no fault.
    Rig r(start, true);
    CHECK(r.out.state() == State::DroppingOut);
    r.steps(6);
    CHECK(r.out.state() == State::Off && r.out.faultCount() == 0);
    // One that is welded is caught even then.
    Rig w(start, true);
    w.k2.welded = true;
    w.steps(12);
    CHECK(w.out.fault() == Fault::Welded && w.out.faultedContactors() == 2);
}

static void testOffOnQuickly() {
    Rig r;
    r.steps(2);
    r.out.setDesiredState(true);
    r.steps(5);
    r.out.setDesiredState(false);
    r.step();
    r.out.setDesiredState(true);                  // back on mid drop-out
    CHECK(!r.k1.coil.on);                         // not until both are seen open
    r.steps(6);
    CHECK(r.k1.coil.on && r.k2.coil.on);          // then it follows the command
    r.steps(5);
    CHECK(r.out.state() == State::On && r.out.faultCount() == 0);
}

static void testWithEStop() {
    // An e-stop's SafeDevice driving the contactors.
    Rig r;
    SimMirror nc1, nc2, resetButton;   // a SimMirror is just a settable input
    nc1.set(true); nc2.set(true); resetButton.set(false);
    EStop estop(nc1, nc2, r.out, &resetButton);
    r.steps(2);
    CHECK(!r.k1.coil.on);                         // latched at boot
    resetButton.set(true); resetButton.set(false);
    CHECK(r.k1.coil.on && r.k2.coil.on);
    r.steps(5);
    CHECK(r.mainCircuitClosed());
    nc1.set(false); nc2.set(false);               // pressed
    CHECK(!r.k1.coil.on && !r.k2.coil.on);        // in the same call
    r.steps(6);
    CHECK(!r.k1.mainClosed && !r.k2.mainClosed);
    nc1.set(true); nc2.set(true);
    r.steps(5);
    CHECK(!r.k1.coil.on);
    resetButton.set(true); resetButton.set(false);
    r.steps(5);
    CHECK(r.mainCircuitClosed());
    // A welded K1 found on the next stop: the e-stop's reset can't
    // bring it back; the contactor's own reset is refused too.
    r.k1.welded = true;
    nc1.set(false); nc2.set(false);
    r.steps(12);
    CHECK(r.out.fault() == Fault::Welded);
    nc1.set(true); nc2.set(true);
    resetButton.set(true); resetButton.set(false);
    r.steps(5);
    CHECK(!r.k1.coil.on && !r.k2.coil.on);
    CHECK(!r.out.reset());
}

int main() {
    testBootAndNormalCycle();
    testWelded();
    testDeadCoil();
    testSupplyLost();
    testUnexpectedPull();
    testStartInterlock();
    testBrokenFeedbackWire();
    testMirrorStuckClosed();
    testRestartWhileContactorsClosed(0);
    testRestartWhileContactorsClosed(0xFFFFFFFAu);   // the tick counter wraps in the window
    testOffOnQuickly();
    testWithEStop();
    std::printf("%d checks, %d failures\n", g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
}
