#pragma once
// A non-blocking Modbus RTU master on any iTransport (an RS485 UART:
// Stm32HalUartTransport, EspIdfUartTransport, PicoUartTransport...).
//
//   Idle --request--> Pending --gap passed, write() issued--> Awaiting
//   Awaiting --whole answer--> checked --> Idle, listener called
//   Awaiting --timeout--------------------> Idle, listener called (Timeout)
//
// The answer's length follows from the function code and its byte count,
// so no 3.5 character silence detection is needed; instead the line must
// have been quiet for the gap before every request (counted from the end
// of the last exchange and from the last byte heard, so the rest of an
// answer given up on can't be taken for the next one's).
//
// Receiving: the master is the transport's iTransportRxSink. Bytes go
// into a 256 byte single producer, single consumer ring from the
// transport's interrupt (or reader task) and are taken out in main(), so
// nothing is parsed in the interrupt. Bytes that arrive while no answer
// is awaited are dropped. setWake() gives an RTOS owner a hook to wake its
// thread on each byte (a thread flag), so it need not poll.
//
// Driver enable (DE/RE): let the UART drive it (STM32 RS485 mode,
// "Hardware Flow Control (RS485)" in CubeMX, HAL_RS485Ex_Init; ESP-IDF
// UART_MODE_RS485_HALF_DUPLEX), so turnaround needs no timing here. A
// transceiver whose receiver stays on while sending hears its own request:
// set Config::localEcho and the 8 bytes are checked and skipped.
//
// The request is sent from a member buffer (iTransport::write() may send
// straight from it after returning) that is only rewritten once Idle.
// Lifetime: the transport must outlive the master; the master attaches
// itself as the transport's sink in its constructor.
#include <atomic>
#include "ModbusRtu.h"
#include "iTransport.h"

namespace modbus {

class ModbusRtuMaster final : public iModbusMaster, private iTransportRxSink {
public:
    struct Config {
        uint32_t responseTimeoutMs = 100;  // from write() issued to the whole answer
        // At least 3.5 characters plus a tick: 4.0 ms at 9600 baud, 2.0 at
        // 19200; the spec fixes 1.75 ms above 19200. 5 suits 9600 and up.
        uint32_t interFrameGapMs = 5;
        bool localEcho = false;  // the request comes back on RX first
    };
    struct Counters {
        uint32_t ok = 0, timeouts = 0, crcErrors = 0, badResponses = 0, exceptions = 0;
        uint32_t writeRefused = 0;  // write() said busy (retried next main())
    };

    explicit ModbusRtuMaster(iTransport& port);
    ModbusRtuMaster(iTransport& port, const Config& cfg);

    ModbusRtuMaster(const ModbusRtuMaster&) = delete;
    ModbusRtuMaster& operator=(const ModbusRtuMaster&) = delete;

    bool readHoldingRegisters(uint8_t slave, uint16_t start, uint16_t count,
                              uint16_t* dest, iModbusListener& l) override {
        return begin(slave, 0x03, start, count, dest, l);
    }
    bool readInputRegisters(uint8_t slave, uint16_t start, uint16_t count,
                            uint16_t* dest, iModbusListener& l) override {
        return begin(slave, 0x04, start, count, dest, l);
    }
    bool writeSingleRegister(uint8_t slave, uint16_t reg, uint16_t value,
                             iModbusListener& l) override {
        return begin(slave, 0x06, reg, value, nullptr, l);
    }
    bool busy() const override { return state_ != State::Idle; }
    void main(uint32_t nowMs) override;

    // How long main() may sleep before it has something to do: the rest
    // of the gap or of the timeout; kNoDeadline when idle. Bytes arriving
    // earlier come through setWake().
    static constexpr uint32_t kNoDeadline = 0xFFFFFFFFu;
    uint32_t sleepHintMs(uint32_t nowMs) const;

    // fn(ctx) is called from the transport's receive context (an
    // interrupt on STM32) after each byte is queued. Set it before
    // traffic starts. Must not block.
    void setWake(void (*fn)(void*), void* ctx) { wakeCtx_ = ctx; wakeFn_ = fn; }

    const Counters& counters() const { return counters_; }
    uint32_t rxOverflows() const { return overflows_.load(std::memory_order_acquire); }
    const Config& config() const { return cfg_; }

private:
    enum class State : uint8_t { Idle, Pending, Awaiting };
    static constexpr uint16_t kMaxRegs = 125;  // Modbus limit for 0x03/0x04
    static constexpr uint32_t kRing = 256;     // power of two

    void onByteReceived(uint8_t byte) override;  // receive context
    bool pop(uint8_t* b);
    bool drainQuiet(uint32_t nowMs);  // drops what arrived; true if anything did

    bool begin(uint8_t slave, uint8_t fc, uint16_t a, uint16_t b, uint16_t* dest,
               iModbusListener& l);
    size_t expectedLength() const;  // 0 = not known yet
    Result check(uint8_t& exceptionCode);
    void finish(Result r, uint8_t exceptionCode, uint32_t nowMs);

    iTransport& port_;
    Config cfg_;
    Counters counters_{};

    State state_ = State::Idle;
    iModbusListener* listener_ = nullptr;
    uint16_t* dest_ = nullptr;
    uint16_t count_ = 0;
    uint8_t tx_[8] = {};
    uint8_t rx_[5 + 2 * kMaxRegs] = {};
    size_t rxLen_ = 0;
    uint8_t echoSeen_ = 0;
    bool echoBad_ = false;
    uint32_t sentMs_ = 0;
    uint32_t lastFrameMs_ = 0;
    bool haveLastFrame_ = false;

    // receive ring: the receive context writes head_, main() writes tail_
    uint8_t ring_[kRing] = {};
    std::atomic<uint32_t> head_{0};
    std::atomic<uint32_t> tail_{0};
    std::atomic<uint32_t> overflows_{0};
    void (*volatile wakeFn_)(void*) = nullptr;
    void* volatile wakeCtx_ = nullptr;
};

}  // namespace modbus
