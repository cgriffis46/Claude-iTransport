#pragma once
#include "SafeDevice.h"
#include "SafeInput.h"
#include "WirelessSafetyFrame.h"

// An emergency stop, wired or wireless.
//
// EStop is a SafeDevice under its own name, as LightCurtain is: two
// channels (an e-stop button's two normally-closed contacts), the
// output, an optional reset input, latched unsafe at boot, unsafe at
// once when either contact opens or they disagree, safe again only on
// reset() while both are closed. Pulling the button back out does not
// restart anything by itself (ISO 13850; general knowledge, the
// standard was not checked here).
//
// Wired:
//   GpioSafeInput nc1(...), nc2(...);
//   EStop estop(nc1, nc2, output, &resetButton);
//
// Wireless: the pendant runs WirelessEStopTransmitter on its two
// contacts; the zone controller runs WirelessEStopReceiver, whose
// channel1() and channel2() are the contacts as last heard, and an
// EStop on them:
//   AesCmacSafetyMac      key(pairedKey);
//   WirelessEStopReceiver rx(link, pendantId, key, session);
//   EStop                 estop(rx.channel1(), rx.channel2(), output, &resetButton);
//   // safety task, every tick:
//   //   for each frame that came in: rx.onPacket(frame, wsafe::kFrameLen, now);
//   //   rx.poll(now);   // judges the pendant, polls it when due
//   //   link.flush();   // after every owner's poll(): one round
// The reset input belongs at the machine, where whoever resets it can
// see the danger zone, not on the pendant.
//
// The receiver polls the pendant every pollPeriodTicks; the pendant
// answers each poll, and sends at once when pressed. While the network
// is good a press costs one packet's latency; if the press and the
// next answers are lost, the stop comes at timeoutTicks after the last
// fresh answer's poll (see WirelessSafetyFrame.h). That timeout, plus
// the controller's cycle, the output and the contactor's drop-out, is
// the worst-case response.
//
// A wireless e-stop stops the machine when it can't be heard (out of
// range, jammed, flat battery). That is the point, and also the
// nuisance: the timeout is a trade between response time and spurious
// stops. IEC 60204-1 treats e-stops on cableless control stations
// separately (general knowledge, not checked here): whether a wireless
// e-stop may be the only e-stop for a given machine is a question for
// its risk assessment, not something this code settles.
class EStop : public SafeDevice {
public:
    EStop(SafeInput& contact1, SafeInput& contact2, SafeOutput& output,
          SafeInput* resetInput = nullptr)
        : SafeDevice(contact1, contact2, output, resetInput) {}
};

// The pendant's side: answers the controller's polls with its two
// contacts' state, and sends at once when either opens.
class WirelessEStopTransmitter {
public:
    // Flag bits: set = that contact is closed (not pressed). An
    // all-zero frame is "pressed".
    static constexpr uint8_t kFlagContact1Closed = 0x01;
    static constexpr uint8_t kFlagContact2Closed = 0x02;
    static constexpr uint8_t kKnownFlags = kFlagContact1Closed | kFlagContact2Closed;

    // All references must outlive this. contact1/contact2: the two
    // normally-closed contacts (safe = closed). boot: see
    // WirelessSafetyFrame.h (one more at every start, kept in flash).
    WirelessEStopTransmitter(wsafe::iSafetyLink& link, const Safe& contact1, const Safe& contact2,
                             uint32_t deviceId, uint16_t boot, const wsafe::iSafetyMac& mac,
                             const wsafe::Responder::Config& config = wsafe::Responder::Config())
        : contact1_(contact1), contact2_(contact2),
          responder_(link, wsafe::Kind::EStop, deviceId, boot, mac, config) {}

    // A whole frame from the controller (a poll).
    wsafe::Responder::PollResult onPacket(const uint8_t* data, size_t len, uint32_t nowTicks) {
        return responder_.onPacket(data, len, nowTicks);
    }

    // Call every tick, after onPacket() for what came in.
    void poll(uint32_t nowTicks);

    const wsafe::Responder& responder() const { return responder_; }

private:
    const Safe&      contact1_;
    const Safe&      contact2_;
    wsafe::Responder responder_;
};

// The zone controller's side: one paired pendant. channel1()/channel2()
// are safe while the pendant is trusted (fresh answers, recently) and
// says that contact is closed.
class WirelessEStopReceiver {
public:
    // link and mac (the pendant's paired key) must outlive this.
    // session: the controller's, random and nonzero at each boot.
    WirelessEStopReceiver(wsafe::iSafetyLink& link, uint32_t deviceId, const wsafe::iSafetyMac& mac,
                          uint32_t session,
                          const wsafe::Peer::Config& config = wsafe::Peer::Config());

    // A whole frame, in the safety task. Frames from other devices are
    // ignored (NotForUs).
    wsafe::Peer::Result onPacket(const uint8_t* data, size_t len, uint32_t nowTicks);

    // Call every tick: polls the pendant when due; a pendant without a
    // fresh answer for timeoutTicks turns both channels unsafe. Then
    // (after every other owner's poll()) the application calls
    // link.flush().
    void poll(uint32_t nowTicks);

    SafeInput& channel1() { return channel1_; }
    SafeInput& channel2() { return channel2_; }

    const wsafe::Peer& peer() const { return peer_; }

private:
    // One contact as heard: the same value on both of its own channels,
    // as SafeInput describes for a single physical signal.
    class Channel : public SafeInput {
    public:
        void set(bool safe) {
            setSafe1State(safe);
            setSafe2State(safe);
        }
    };

    void update();

    wsafe::iSafetyLink& link_;
    wsafe::Peer         peer_;
    Channel             channel1_;
    Channel             channel2_;
};
