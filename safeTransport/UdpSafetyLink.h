#pragma once
#include <cstddef>
#include <cstdint>
#include "DatagramPort.h"
#include "WirelessSafetyFrame.h"

// wsafe::iSafetyLink over UDP: the zone controller's (and a device's)
// way onto Ethernet or Wi-Fi.
//
// Each device id has a route: the address and port its frames go to.
// That is the device itself, or the gateway it sits behind; devices
// that share an address share a datagram. send() only collects a frame
// into its address's bundle; flush() sends one datagram per address
// with frames waiting. So one poll round to a gateway with five devices
// behind it is one datagram there, and the gateway answers with one
// back (WirelessSafetyFrame.h: frames end to end, passed through
// unchanged). A device uses the same class with one route, its own id
// to the controller's address.
//
// Calling it, once a tick in the safety task:
//   link.receive([&](const uint8_t* frame) {
//       estopRx.onPacket(frame, wsafe::kFrameLen, now);   // each takes its own
//       loto.onPacket(frame, wsafe::kFrameLen, now);      // devices' frames
//   });
//   estopRx.poll(now);
//   loto.poll(now);
//   link.flush();
//
// receive() takes at most maxDatagramsPerPoll datagrams a call, so a
// flood can't hold the safety task; the rest wait in the socket (or are
// dropped by it), which the protocol sees as lost frames, and a device
// that can't get through times out: unsafe. Datagrams from an address
// that is no route's are dropped before any frame is looked at. That is
// only a filter (a source address is easy to forge); the frames' own
// MACs are what is trusted. A datagram that isn't whole frames is
// dropped whole.
//
// A bundle that fills before flush() is sent at once and a new one
// started. A datagram that can't be sent is dropped and counted, not
// kept: the next round's polls replace it, and late frames are no use.
//
// Routes are set by the application (fixed addresses, or what the
// device registry learns; not built yet). No dynamic allocation:
// MaxDevices routes, MaxEndpoints addresses, FramesPerDatagram frames a
// datagram (8 x 34 = 272 bytes, well inside one Ethernet frame).
template <size_t MaxDevices = 32, size_t MaxEndpoints = 8, size_t FramesPerDatagram = 8>
class UdpSafetyLink : public wsafe::iSafetyLink {
public:
    static constexpr size_t kMaxDatagram = FramesPerDatagram * wsafe::kFrameLen;

    struct Stats {
        uint32_t datagramsSent = 0;
        uint32_t framesSent = 0;
        uint32_t sendFailures = 0;      // datagrams the port wouldn't take (dropped)
        uint32_t noRoute = 0;           // send() for a device with no route
        uint32_t datagramsReceived = 0;
        uint32_t framesReceived = 0;
        uint32_t unknownSource = 0;     // from an address that is no route's
        uint32_t badLength = 0;         // not whole frames, or too long
        uint32_t receiveErrors = 0;
    };

    // port must outlive this.
    explicit UdpSafetyLink(wsafe::iDatagramPort& port, size_t maxDatagramsPerPoll = 16)
        : port_(port), maxDatagramsPerPoll_(maxDatagramsPerPoll ? maxDatagramsPerPoll : 1) {}

    // Routes deviceId's frames to `to`. False if the id already has a
    // route, or there's no room for it or for a new address.
    bool addRoute(uint32_t deviceId, const wsafe::Endpoint& to) {
        if (findRoute(deviceId) >= 0 || routeCount_ >= MaxDevices) return false;
        int ep = findEndpoint(to);
        if (ep < 0) {
            if (endpointCount_ >= MaxEndpoints) return false;
            ep = static_cast<int>(endpointCount_++);
            endpoints_[ep].addr = to;
            endpoints_[ep].bundle.clear();
            endpoints_[ep].routes = 0;
        }
        routes_[routeCount_].deviceId = deviceId;
        routes_[routeCount_].endpoint = static_cast<uint8_t>(ep);
        ++routeCount_;
        ++endpoints_[ep].routes;
        return true;
    }

    // Removes deviceId's route; the address stays until no route uses
    // it. False if there was none.
    bool removeRoute(uint32_t deviceId) {
        const int r = findRoute(deviceId);
        if (r < 0) return false;
        const uint8_t ep = routes_[r].endpoint;
        for (size_t i = static_cast<size_t>(r); i + 1 < routeCount_; ++i) routes_[i] = routes_[i + 1];
        --routeCount_;
        if (--endpoints_[ep].routes == 0) removeEndpoint(ep);
        return true;
    }

    size_t routeCount() const { return routeCount_; }
    size_t endpointCount() const { return endpointCount_; }

    // wsafe::iSafetyLink: collects the frame for its device's address.
    bool send(uint32_t deviceId, const uint8_t* frame, size_t len) override {
        const int r = findRoute(deviceId);
        if (r < 0 || len != wsafe::kFrameLen) {
            ++stats_.noRoute;
            return false;
        }
        Ep& ep = endpoints_[routes_[r].endpoint];
        if (ep.bundle.full()) sendBundle(ep);
        return ep.bundle.add(frame);
    }

    // One datagram per address with frames waiting.
    void flush() override {
        for (size_t i = 0; i < endpointCount_; ++i) {
            if (endpoints_[i].bundle.count() != 0) sendBundle(endpoints_[i]);
        }
    }

    // Takes up to maxDatagramsPerPoll datagrams and calls fn(frame) for
    // each frame (kFrameLen bytes) in them. Returns the frames handed on.
    template <typename Fn>
    unsigned receive(Fn fn) {
        unsigned frames = 0;
        for (size_t n = 0; n < maxDatagramsPerPoll_; ++n) {
            wsafe::Endpoint from;
            const long len = port_.receiveFrom(rx_, sizeof rx_, from);
            if (len == 0) break;
            if (len < 0) {
                ++stats_.receiveErrors;
                break;
            }
            ++stats_.datagramsReceived;
            if (findEndpoint(from) < 0) {
                ++stats_.unknownSource;
                continue;
            }
            if (static_cast<size_t>(len) > kMaxDatagram) {
                ++stats_.badLength;
                continue;
            }
            const size_t got = wsafe::forEachFrame(rx_, static_cast<size_t>(len), fn);
            if (got == 0) {
                ++stats_.badLength;
                continue;
            }
            stats_.framesReceived += static_cast<uint32_t>(got);
            frames += static_cast<unsigned>(got);
        }
        return frames;
    }

    const Stats& stats() const { return stats_; }

private:
    struct Ep {
        wsafe::Endpoint                       addr;
        wsafe::FrameBundle<FramesPerDatagram> bundle;
        size_t                                routes = 0;
    };
    struct Route {
        uint32_t deviceId = 0;
        uint8_t  endpoint = 0;
    };
    static_assert(MaxEndpoints <= 255, "endpoint index is a byte");
    static_assert(FramesPerDatagram >= 1, "at least one frame a datagram");

    int findRoute(uint32_t deviceId) const {
        for (size_t i = 0; i < routeCount_; ++i) {
            if (routes_[i].deviceId == deviceId) return static_cast<int>(i);
        }
        return -1;
    }
    int findEndpoint(const wsafe::Endpoint& e) const {
        for (size_t i = 0; i < endpointCount_; ++i) {
            if (endpoints_[i].addr == e) return static_cast<int>(i);
        }
        return -1;
    }
    void removeEndpoint(uint8_t ep) {
        for (size_t i = ep; i + 1 < endpointCount_; ++i) endpoints_[i] = endpoints_[i + 1];
        --endpointCount_;
        for (size_t i = 0; i < routeCount_; ++i) {
            if (routes_[i].endpoint > ep) --routes_[i].endpoint;
        }
    }
    void sendBundle(Ep& ep) {
        if (port_.sendTo(ep.addr, ep.bundle.data(), ep.bundle.size())) {
            ++stats_.datagramsSent;
            stats_.framesSent += static_cast<uint32_t>(ep.bundle.count());
        } else {
            ++stats_.sendFailures;
        }
        ep.bundle.clear();
    }

    wsafe::iDatagramPort& port_;
    size_t                maxDatagramsPerPoll_;
    Route                 routes_[MaxDevices];
    size_t                routeCount_ = 0;
    Ep                    endpoints_[MaxEndpoints];
    size_t                endpointCount_ = 0;
    uint8_t               rx_[kMaxDatagram + 1] = {0};   // one more, so a too-long one shows
    Stats                 stats_;
};
