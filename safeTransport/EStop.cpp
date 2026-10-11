#include "EStop.h"
#include "SafeInterlock.h"

void WirelessEStopTransmitter::poll(uint32_t nowTicks) {
    uint8_t flags = 0;
    if (SafeInterlock::isFullySafe(contact1_)) flags |= kFlagContact1Closed;
    if (SafeInterlock::isFullySafe(contact2_)) flags |= kFlagContact2Closed;
    responder_.poll(flags, 0, nowTicks);
}

WirelessEStopReceiver::WirelessEStopReceiver(wsafe::iSafetyLink& link, uint32_t deviceId,
                                             const wsafe::iSafetyMac& mac, uint32_t session,
                                             const wsafe::Peer::Config& config)
    : link_(link) {
    peer_.configure(deviceId, wsafe::Kind::EStop, WirelessEStopTransmitter::kKnownFlags, mac,
                    session, config);
}

wsafe::Peer::Result WirelessEStopReceiver::onPacket(const uint8_t* data, size_t len,
                                                    uint32_t nowTicks) {
    const wsafe::Peer::Result r = peer_.accept(data, len, nowTicks);
    update();
    return r;
}

void WirelessEStopReceiver::poll(uint32_t nowTicks) {
    peer_.poll(link_, nowTicks);
    update();
}

void WirelessEStopReceiver::update() {
    const bool    trusted = peer_.trusted();
    const uint8_t flags   = peer_.flags();
    channel1_.set(trusted && (flags & WirelessEStopTransmitter::kFlagContact1Closed) != 0);
    channel2_.set(trusted && (flags & WirelessEStopTransmitter::kFlagContact2Closed) != 0);
}
