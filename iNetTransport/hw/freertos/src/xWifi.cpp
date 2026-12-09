#include "xWifi.h"
#include <cstring>

static bool copyBounded(char* dst, const char* src, size_t max) {
    if (src == nullptr) return false;
    const size_t n = std::strlen(src);
    if (n > max) return false;
    std::memcpy(dst, src, n + 1);
    return true;
}

bool xWifi::join(const char* ssid, const char* passphrase, uint32_t timeoutMs) {
    if (events_ == nullptr) return false; // begin() first
    if (ssid == nullptr || ssid[0] == 0) return false;   // no network named
    if (!copyBounded(ssid_, ssid, kMaxSsid)) return false;
    if (!copyBounded(pass_, passphrase ? passphrase : "", kMaxPassphrase)) return false;

    xEventGroupClearBits(events_, kIfLink | kIfJoinFailed);
    Msg m;
    m.op = Op::Join;
    if (!post(m, timeoutMs)) return false;
    const EventBits_t b = xEventGroupWaitBits(events_, kIfLink | kIfJoinFailed, pdFALSE, pdFALSE, toTicks(timeoutMs));
    return (b & kIfLink) != 0;
}

void xWifi::leave(uint32_t timeoutMs) {
    if (events_ == nullptr) return;
    Msg m;
    m.op = Op::Leave;
    if (!post(m, timeoutMs)) return;
    xEventGroupWaitBits(events_, kIfLinkDown, pdFALSE, pdFALSE, toTicks(timeoutMs));
}

bool xWifi::startAccessPoint(const char* ssid, const char* passphrase, uint8_t channel, uint32_t timeoutMs) {
    if (events_ == nullptr) return false; // begin() first
    if (ssid == nullptr || ssid[0] == 0) return false;
    if (!copyBounded(ssid_, ssid, kMaxSsid)) return false;
    if (!copyBounded(pass_, passphrase ? passphrase : "", kMaxPassphrase)) return false;

    xEventGroupClearBits(events_, kIfLink | kIfJoinFailed);
    Msg m;
    m.op = Op::StartAp;
    m.port = channel;
    if (!post(m, timeoutMs)) return false;
    // A refusal is answered as a JoinFailed (handleOther), so this never
    // waits out the timeout for nothing.
    const EventBits_t b = xEventGroupWaitBits(events_, kIfLink | kIfJoinFailed, pdFALSE, pdFALSE, toTicks(timeoutMs));
    return (b & kIfLink) != 0;
}

xWifi::~xWifi() {
    if (scanMutex_) vSemaphoreDelete(scanMutex_);
}

int xWifi::scan(WifiNetwork* out, size_t max, uint32_t timeoutMs) {
    if (events_ == nullptr || scanMutex_ == nullptr) return -1;   // begin() first
    if (xSemaphoreTake(scanMutex_, toTicks(timeoutMs)) != pdTRUE) return -1;
    Msg m;
    m.op = Op::Scan;
    m.id = ++scanSeq_;
    if (m.id == 0) m.id = ++scanSeq_;    // 0 is no answer yet
    xEventGroupClearBits(events_, kIfScanned);
    int n = -1;
    if (post(m, timeoutMs) && waitAnswer(kIfScanned, scanId_, m.id, timeoutMs)) {
        taskENTER_CRITICAL();
        n = scanCount_;
        taskEXIT_CRITICAL();
        // Ours and over: nothing writes scan_ until our next request.
        for (int i = 0; i < n && static_cast<size_t>(i) < max && out != nullptr; ++i) out[i] = scan_[i];
    }
    xSemaphoreGive(scanMutex_);
    return n;
}

// The passphrase's copy, once the device has its own.
static void wipe(char* p, size_t n) {
    volatile char* v = p;
    for (size_t i = 0; i < n; ++i) v[i] = 0;
}

// Driver thread. A link that comes up is the access point only if the
// device says so, set before the base class wakes waiters on the link.
void xWifi::deviceEvent(DeviceEvent ev) {
    if (ev == DeviceEvent::LinkUp) ap_ = wifi_.accessPoint();
    xNetInterface::deviceEvent(ev);
}

// Driver thread. The device copies the strings before returning.
void xWifi::handleOther(const Msg& m) {
    switch (m.op) {
    case Op::Join:  ap_ = false; wifi_.join(ssid_, pass_); break;
    case Op::Leave: ap_ = false; wifi_.leave(); break;
    case Op::StartAp:
        if (wifi_.startAccessPoint(ssid_, pass_, static_cast<uint8_t>(m.port))) {
            ap_ = true;
        } else {                         // refused: no event follows from the device
            xEventGroupSetBits(events_, kIfJoinFailed);
        }
        break;
    case Op::Scan:
        if (wifi_.scan(scan_, kMaxScan)) {
            activeScanId_ = m.id;
        } else {                         // refused: answered at once, for this request only
            taskENTER_CRITICAL();
            scanId_ = m.id;
            scanCount_ = -1;
            taskEXIT_CRITICAL();
            xEventGroupSetBits(events_, kIfScanned);
        }
        break;
    default: break;
    }
    if (m.op == Op::Join || m.op == Op::StartAp) wipe(pass_, sizeof(pass_));
}

void xWifi::scanned(int count) {
    taskENTER_CRITICAL();
    scanId_ = activeScanId_;
    scanCount_ = count;
    taskEXIT_CRITICAL();
    xEventGroupSetBits(events_, kIfScanned);
}
