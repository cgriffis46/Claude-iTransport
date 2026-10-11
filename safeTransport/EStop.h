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
// contacts; the machine runs WirelessEStopReceiver, whose channel1()
// and channel2() are the contacts as heard over the air, and an EStop
// on them:
//   AesCmacSafetyMac            key(pairedKey);
//   WirelessEStopReceiver       rx(pendantId, key);
//   EStop                       estop(rx.channel1(), rx.channel2(), output, &resetButton);
//   // safety task, every tick:
//   //   for each packet from the radio: rx.onPacket(data, len, now);
//   //   rx.poll(now);
// The reset input belongs at the machine, where whoever resets it can
// see the danger zone, not on the pendant.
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

// The pendant's side: reads its two contacts and sends their state
// every periodTicks, and at once when either changes.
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
    WirelessEStopTransmitter(iTransport& radio, const Safe& contact1, const Safe& contact2,
                             uint32_t deviceId, uint16_t boot, const wsafe::iSafetyMac& mac,
                             const wsafe::Sender::Config& config = wsafe::Sender::Config())
        : contact1_(contact1), contact2_(contact2),
          sender_(radio, wsafe::Kind::EStop, deviceId, boot, mac, config) {}

    // Call every tick.
    void poll(uint32_t nowTicks);

    uint32_t framesSent() const { return sender_.framesSent(); }

private:
    const Safe&   contact1_;
    const Safe&   contact2_;
    wsafe::Sender sender_;
};

// The machine's side: one paired pendant. channel1()/channel2() are
// safe while the pendant is trusted (heard recently, since its start)
// and says that contact is closed.
class WirelessEStopReceiver {
public:
    // mac (the pendant's paired key) must outlive this.
    WirelessEStopReceiver(uint32_t deviceId, const wsafe::iSafetyMac& mac,
                          const wsafe::Peer::Config& config = wsafe::Peer::Config());

    // A whole packet from the radio, in the safety task. Frames from
    // other devices are ignored (NotForUs).
    wsafe::Peer::Result onPacket(const uint8_t* data, size_t len, uint32_t nowTicks);

    // Call every tick: a silent pendant turns both channels unsafe.
    void poll(uint32_t nowTicks);

    SafeInput& channel1() { return channel1_; }
    SafeInput& channel2() { return channel2_; }

    bool                       linkTrusted() const { return peer_.trusted(); }
    const wsafe::Peer::Stats&  stats() const { return peer_.stats(); }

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

    wsafe::Peer peer_;
    Channel     channel1_;
    Channel     channel2_;
};
