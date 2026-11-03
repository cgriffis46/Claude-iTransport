#include "ModbusRtuMaster.h"

namespace modbus {

ModbusRtuMaster::ModbusRtuMaster(iTransport& port) : ModbusRtuMaster(port, Config{}) {}

ModbusRtuMaster::ModbusRtuMaster(iTransport& port, const Config& cfg) : port_(port), cfg_(cfg) {
    port_.setRxSink(*this);  // the object is whole by now (see iTransport.h)
}

// --- receive ring (same scheme as isensor's ByteRing) ----------------------

void ModbusRtuMaster::onByteReceived(uint8_t byte) {
    const uint32_t head = head_.load(std::memory_order_relaxed);
    const uint32_t tail = tail_.load(std::memory_order_acquire);
    if (head - tail >= kRing) {
        overflows_.store(overflows_.load(std::memory_order_relaxed) + 1, std::memory_order_release);
    } else {
        ring_[head & (kRing - 1)] = byte;
        head_.store(head + 1, std::memory_order_release);
    }
    void (*fn)(void*) = wakeFn_;
    if (fn) fn(wakeCtx_);
}

bool ModbusRtuMaster::pop(uint8_t* b) {
    const uint32_t tail = tail_.load(std::memory_order_relaxed);
    if (tail == head_.load(std::memory_order_acquire)) return false;
    *b = ring_[tail & (kRing - 1)];
    tail_.store(tail + 1, std::memory_order_release);
    return true;
}

bool ModbusRtuMaster::drainQuiet(uint32_t nowMs) {
    const uint32_t head = head_.load(std::memory_order_acquire);
    if (head == tail_.load(std::memory_order_relaxed)) return false;
    tail_.store(head, std::memory_order_release);
    lastFrameMs_ = nowMs;  // the gap counts from this byte
    haveLastFrame_ = true;
    return true;
}

// --- requests --------------------------------------------------------------

bool ModbusRtuMaster::begin(uint8_t slave, uint8_t fc, uint16_t a, uint16_t b,
                            uint16_t* dest, iModbusListener& l) {
    if (state_ != State::Idle) return false;
    if (slave == 0 || slave > 247) return false;
    if ((fc == 0x03 || fc == 0x04) && (b == 0 || b > kMaxRegs || dest == nullptr)) return false;

    tx_[0] = slave;
    tx_[1] = fc;
    tx_[2] = static_cast<uint8_t>(a >> 8);
    tx_[3] = static_cast<uint8_t>(a);
    tx_[4] = static_cast<uint8_t>(b >> 8);
    tx_[5] = static_cast<uint8_t>(b);
    const uint16_t crc = crc16(tx_, 6);
    tx_[6] = static_cast<uint8_t>(crc);
    tx_[7] = static_cast<uint8_t>(crc >> 8);

    listener_ = &l;
    dest_ = dest;
    count_ = b;
    state_ = State::Pending;  // sent from main()
    return true;
}

void ModbusRtuMaster::main(uint32_t nowMs) {
    switch (state_) {
    case State::Idle:
        drainQuiet(nowMs);  // nobody asked: line noise, a late answer
        break;

    case State::Pending:
        // The line must have been quiet for the gap: since the last
        // exchange ended and since the last byte heard (the rest of an
        // answer given up on, another master, noise).
        if (drainQuiet(nowMs)) break;
        if (haveLastFrame_ && static_cast<uint32_t>(nowMs - lastFrameMs_) < cfg_.interFrameGapMs)
            break;
        rxLen_ = 0;
        echoSeen_ = 0;
        echoBad_ = false;
        if (!port_.write(tx_, sizeof tx_)) {  // a send still in flight: next time
            ++counters_.writeRefused;
            break;
        }
        sentMs_ = nowMs;
        state_ = State::Awaiting;
        break;

    case State::Awaiting: {
        uint8_t b;
        while (pop(&b)) {
            if (cfg_.localEcho && echoSeen_ < sizeof tx_) {
                if (b != tx_[echoSeen_]) echoBad_ = true;
                ++echoSeen_;
                continue;
            }
            if (rxLen_ < sizeof rx_) rx_[rxLen_++] = b;  // extra bytes ignored
        }
        if (echoBad_) {  // our own request came back wrong: a collision
            finish(Result::BadResponse, 0, nowMs);
            break;
        }
        const size_t want = expectedLength();
        if (want != 0 && (rxLen_ >= want || want > sizeof rx_)) {
            uint8_t exc = 0;
            const Result r = check(exc);
            finish(r, exc, nowMs);
        } else if (static_cast<uint32_t>(nowMs - sentMs_) > cfg_.responseTimeoutMs) {
            finish(Result::Timeout, 0, nowMs);
        }
        break;
    }
    }
}

uint32_t ModbusRtuMaster::sleepHintMs(uint32_t nowMs) const {
    switch (state_) {
    case State::Pending: {
        if (!haveLastFrame_) return 0;
        const uint32_t gone = nowMs - lastFrameMs_;
        return gone >= cfg_.interFrameGapMs ? 0 : cfg_.interFrameGapMs - gone;
    }
    case State::Awaiting: {
        const uint32_t gone = nowMs - sentMs_;
        return gone > cfg_.responseTimeoutMs ? 0 : cfg_.responseTimeoutMs - gone + 1;
    }
    default:
        return kNoDeadline;
    }
}

size_t ModbusRtuMaster::expectedLength() const {
    if (rxLen_ < 2) return 0;
    if (rx_[1] & 0x80) return 5;  // address, function | 0x80, code, CRC
    switch (tx_[1]) {
    case 0x03:
    case 0x04:
        return rxLen_ < 3 ? 0 : 5u + rx_[2];  // address, function, n, data[n], CRC
    case 0x06:
        return 8;  // the request echoed
    default:
        return 0;
    }
}

Result ModbusRtuMaster::check(uint8_t& exceptionCode) {
    const size_t n = expectedLength();
    if (n > sizeof rx_) return Result::BadResponse;  // byte count past any real answer
    const uint16_t crc = static_cast<uint16_t>(rx_[n - 2] | (rx_[n - 1] << 8));
    if (crc16(rx_, n - 2) != crc) return Result::CrcError;
    if (rx_[0] != tx_[0]) return Result::BadResponse;

    if (rx_[1] == (tx_[1] | 0x80)) {
        exceptionCode = rx_[2];
        return Result::Exception;
    }
    if (rx_[1] != tx_[1]) return Result::BadResponse;

    if (tx_[1] == 0x06) {
        for (int i = 0; i < 6; ++i)
            if (rx_[i] != tx_[i]) return Result::BadResponse;
        return Result::Ok;
    }
    if (rx_[2] != 2 * count_) return Result::BadResponse;
    for (uint16_t i = 0; i < count_; ++i)
        dest_[i] = static_cast<uint16_t>((rx_[3 + 2 * i] << 8) | rx_[4 + 2 * i]);
    return Result::Ok;
}

void ModbusRtuMaster::finish(Result r, uint8_t exceptionCode, uint32_t nowMs) {
    switch (r) {
    case Result::Ok:          ++counters_.ok; break;
    case Result::Timeout:     ++counters_.timeouts; break;
    case Result::CrcError:    ++counters_.crcErrors; break;
    case Result::BadResponse: ++counters_.badResponses; break;
    case Result::Exception:   ++counters_.exceptions; break;
    }
    iModbusListener* l = listener_;
    listener_ = nullptr;
    dest_ = nullptr;
    state_ = State::Idle;  // idle before the callback, so it can start the next request
    lastFrameMs_ = nowMs;
    haveLastFrame_ = true;
    if (l) l->onModbusComplete(r, exceptionCode, nowMs);
}

}  // namespace modbus
