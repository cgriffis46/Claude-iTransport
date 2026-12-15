#include "xModbusTcpServer.h"
#include <string.h>
#include "FreeRTOS.h"
#include "task.h"

xModbusTcpServer::xModbusTcpServer(xNetInterface& net, mbtcp::iModbusData& data, const Config& cfg)
    : net_(net), data_(data), cfg_(cfg), sock_(net) {}

xModbusTcpServer::Stats xModbusTcpServer::stats() const {
    Stats s;
    s.accepted = accepted_.load();
    s.requests = requests_.load();
    s.exceptions = exceptions_.load();
    s.badFrames = badFrames_.load();
    s.timeouts = timeouts_.load();
    s.listenEnded = listenEnded_.load();
    s.connected = connected_.load();
    return s;
}

void xModbusTcpServer::run() {
    while (!stopping_.load()) {
        if (!net_.waitAddress(500)) continue;
        if (!sock_.listen(cfg_.port, 1000)) {
            sock_.stop(1000);
            vTaskDelay(xNetInterface::toTicks(200));   // no socket free: try again shortly
            continue;
        }
        // accept() returns at once, false, once the listen has ended (the
        // interface closed every socket: a lost link, a module reset):
        // listen again after a pause, never spinning (xHttpServer's lesson:
        // a spinning thread starves the ones below it).
        bool accepted = false;
        while (!stopping_.load() && !(accepted = sock_.accept(500)) && !sock_.closed()) {
        }
        if (accepted && !stopping_.load()) {
            accepted_.fetch_add(1);
            connected_.store(true);
            serve();
            connected_.store(false);
        } else if (!stopping_.load()) {
            listenEnded_.fetch_add(1);
            vTaskDelay(xNetInterface::toTicks(200));
        }
        sock_.stop(1000);
    }
}

void xModbusTcpServer::serve() {
    uint8_t req[mbtcp::kMaxAduBytes];
    uint8_t resp[mbtcp::kMaxAduBytes];
    size_t have = 0;
    TickType_t lastRequest = xTaskGetTickCount();
    const TickType_t idle = xNetInterface::toTicks(cfg_.idleTimeoutMs);
    while (!stopping_.load()) {
        const int32_t n = sock_.read(req + have, sizeof req - have, 500);
        if (n < 0) return;   // the client closed (or the link went)
        if (n == 0) {
            if (xTaskGetTickCount() - lastRequest >= idle) {
                timeouts_.fetch_add(1);
                return;
            }
            continue;
        }
        have += static_cast<size_t>(n);
        // Every whole ADU at the front, in order.
        for (;;) {
            const int32_t len = mbtcp::aduLength(req, have);
            if (len < 0) {
                badFrames_.fetch_add(1);
                return;
            }
            if (len == 0 || static_cast<size_t>(len) > have) break;
            mbtcp::Stats st = {0, 0};
            const size_t out = mbtcp::handleAdu(data_, req, static_cast<size_t>(len), resp, sizeof resp, &st);
            requests_.fetch_add(st.requests);
            exceptions_.fetch_add(st.exceptions);
            lastRequest = xTaskGetTickCount();
            if (out > 0 &&
                sock_.write(resp, out, cfg_.writeTimeoutMs) != static_cast<int32_t>(out)) {
                return;   // the client isn't taking its answers
            }
            have -= static_cast<size_t>(len);
            memmove(req, req + len, have);
        }
    }
}
