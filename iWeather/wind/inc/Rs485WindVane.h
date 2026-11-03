#pragma once
// iWindVane over Modbus RTU: the AS5600 vane board (WindVaneRegisters.h)
// on a shared ModbusRtuMaster (itransport). main() starts a poll when one
// is due; the answer comes through onModbusComplete() from the master's
// main(). The owner polls both (the master first).
//
//   modbus::ModbusRtuMaster bus(rs485Uart);   // an iTransport
//   wind::Rs485WindVane vane(bus);
//   loop: bus.main(now); vane.main(now);
//
// Faults: no magnet or no AS5600 is SensorFault; a sample counter that
// stops moving is Stale; failuresBeforeFault bus errors in a row are
// Timeout or CommError (fewer just let the reading age). Too weak or too
// strong a magnet is only a warning (diagnostics().status).
#include "ModbusRtu.h"
#include "WindVaneBase.h"
#include "WindVaneRegisters.h"

namespace wind {

class Rs485WindVane final : public WindVaneBase, private modbus::iModbusListener {
public:
    struct Config {
        uint8_t slaveAddress = wvreg::kDefaultAddress;
        uint32_t pollPeriodMs = 250;        // start to start
        uint8_t failuresBeforeFault = 3;    // bus errors in a row
        uint8_t frozenPollsBeforeStale = 8; // SampleCounter unchanged this many polls
    };
    struct Diagnostics {
        uint16_t status = 0, rawAngle = 0, agc = 0, magnitude = 0, firmware = 0;
        modbus::Result lastResult = modbus::Result::Ok;
        uint8_t lastException = 0;
        uint32_t polls = 0, failures = 0;
    };

    // bus must outlive the vane.
    explicit Rs485WindVane(modbus::iModbusMaster& bus) : Rs485WindVane(bus, Config{}) {}
    Rs485WindVane(modbus::iModbusMaster& bus, const Config& cfg) : bus_(bus), cfg_(cfg) {}

    void main(uint32_t nowMs) override {
        if (waiting_) return;
        if (started_ && static_cast<uint32_t>(nowMs - lastPollMs_) < cfg_.pollPeriodMs) return;
        if (bus_.readInputRegisters(cfg_.slaveAddress, 0, wvreg::kInputCount, regs_, *this)) {
            waiting_ = true;
            // start to start: a late poll doesn't push the next one back
            lastPollMs_ = started_ && static_cast<uint32_t>(nowMs - lastPollMs_) < 2 * cfg_.pollPeriodMs
                        ? lastPollMs_ + cfg_.pollPeriodMs : nowMs;
            started_ = true;
            ++diag_.polls;
        }  // the bus is busy with another device: next time
    }

    const Diagnostics& diagnostics() const { return diag_; }
    const Config& config() const { return cfg_; }

private:
    void onModbusComplete(modbus::Result r, uint8_t exc, uint32_t nowMs) override {
        waiting_ = false;
        diag_.lastResult = r;
        diag_.lastException = exc;

        if (r != modbus::Result::Ok) {
            ++diag_.failures;
            if (consecutiveFailures_ < 255) ++consecutiveFailures_;
            if (consecutiveFailures_ >= cfg_.failuresBeforeFault)
                publishFault(r == modbus::Result::Timeout ? Status::Timeout : Status::CommError, nowMs);
            return;
        }
        consecutiveFailures_ = 0;

        diag_.status = regs_[wvreg::Status];
        diag_.rawAngle = regs_[wvreg::RawAngle];
        diag_.agc = regs_[wvreg::Agc];
        diag_.magnitude = regs_[wvreg::Magnitude];
        diag_.firmware = regs_[wvreg::FirmwareVersion];

        const uint16_t counter = regs_[wvreg::SampleCounter];
        if (haveCounter_ && counter == lastCounter_) {
            if (frozenPolls_ < 255) ++frozenPolls_;
        } else {
            frozenPolls_ = 0;
        }
        lastCounter_ = counter;
        haveCounter_ = true;

        if ((diag_.status & wvreg::SensorI2cFault) || !(diag_.status & wvreg::MagnetDetected)) {
            publishFault(Status::SensorFault, nowMs);
        } else if (frozenPolls_ >= cfg_.frozenPollsBeforeStale) {
            publishFault(Status::Stale, nowMs);
        } else {
            publish(static_cast<float>(regs_[wvreg::RawAngle] & 0x0FFF) * (360.0f / 4096.0f), nowMs);
        }
    }

    modbus::iModbusMaster& bus_;
    Config cfg_;
    Diagnostics diag_{};
    uint16_t regs_[wvreg::kInputCount] = {};  // the master writes it: a member
    uint32_t lastPollMs_ = 0;
    uint16_t lastCounter_ = 0;
    uint8_t consecutiveFailures_ = 0;
    uint8_t frozenPolls_ = 0;
    bool waiting_ = false;
    bool started_ = false;
    bool haveCounter_ = false;
};

}  // namespace wind
