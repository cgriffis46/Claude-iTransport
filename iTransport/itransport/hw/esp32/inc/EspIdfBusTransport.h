#pragma once
#include <type_traits>
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "BusTransport.h"

// BusTransport's four platform hooks on ESP-IDF's own FreeRTOS, for the
// buses in hw/esp32 (EspIdfI2CTransport, EspIdfOneWireTransport). The
// same job FreeRtosTransport<TBus> does with CMSIS-RTOS2, which ESP-IDF
// doesn't ship:
//
//   ObtainMutex()/ReleaseMutex()   -> xSemaphoreTake()/xSemaphoreGive()
//   SignalTransferComplete()       -> xTaskNotifyGiveIndexed()
//   WaitForTransfer()              -> ulTaskNotifyTakeIndexed()
//
// The transfers on these buses finish in a bus worker task (see
// EspIdfI2CBus for why), so SignalTransferComplete() is called from a
// task, never an interrupt, and uses the task form.
//
// The wake-up uses its own notification slot, kNotifyIndex (1), so it
// never touches slot 0, which an application uses for its own events
// (an isensor loop sleeping until a pin interrupt, say). Sharing slot 0
// would lose them: a wait that returns clears the slot's pending state,
// whoever's bits woke it. So the application must set
// CONFIG_FREERTOS_TASK_NOTIFICATION_ARRAY_ENTRIES to 2 or more (it is 1
// by default); the static_assert below says so at compile time.
//
// busMutex (the last argument of each bus class) is a SemaphoreHandle_t
// from xSemaphoreCreateMutex(), one per physical bus; the bus objects
// (EspIdfI2CBus, EspIdfOneWireTransport) create it.
//
// Timeouts are FreeRTOS ticks: BusTransport's kMutexTimeoutTicks (100)
// and kTransferTimeoutTicks (50) are 1 s and 0.5 s at ESP-IDF's default
// 100 Hz tick.
template <typename TBus>
class EspIdfBusTransport : public TBus {
    static_assert(std::is_base_of<BusTransport, TBus>::value,
                  "EspIdfBusTransport<TBus> requires TBus to derive from BusTransport.");
    static_assert(configTASK_NOTIFICATION_ARRAY_ENTRIES >= 2,
                  "EspIdfBusTransport wakes tasks on notification index 1: set "
                  "CONFIG_FREERTOS_TASK_NOTIFICATION_ARRAY_ENTRIES=2 (or more) in sdkconfig.");

public:
    using TBus::TBus;

    static constexpr UBaseType_t kNotifyIndex = 1;

protected:
    // Also notes which task is about to issue a transfer, so the worker
    // knows who to wake.
    bool ObtainMutex(uint32_t timeoutTicks) override {
        if (xSemaphoreTake(static_cast<SemaphoreHandle_t>(this->busMutex_),
                           static_cast<TickType_t>(timeoutTicks)) != pdTRUE) {
            return false;
        }
        waitingTask_ = xTaskGetCurrentTaskHandle();
        return true;
    }

    void ReleaseMutex() override {
        xSemaphoreGive(static_cast<SemaphoreHandle_t>(this->busMutex_));
    }

    // The bus worker task. Record the outcome on THIS transport first,
    // then wake the task.
    void SignalTransferComplete(bool failed) override {
        TBus::SignalTransferComplete(failed);
        if (waitingTask_ != nullptr) xTaskNotifyGiveIndexed(waitingTask_, kNotifyIndex);
    }

    // The notification only wakes the task; whether THIS transfer
    // finished is read from the transport (takeCompletion()), as in
    // FreeRtosTransport: a give left over from an earlier transfer that
    // timed out just means "look again".
    bool WaitForTransfer(uint32_t timeoutTicks) override {
        if (this->takeCompletion()) return true;
        ulTaskNotifyTakeIndexed(kNotifyIndex, pdTRUE, static_cast<TickType_t>(timeoutTicks));
        return this->takeCompletion();
    }

private:
    TaskHandle_t waitingTask_ = nullptr;
};
