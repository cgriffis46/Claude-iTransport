#include "main.h"
#include "Stm32BxCan.h"

// ST's HAL calls these (weak, overridable) from HAL_CAN_IRQHandler(). They
// must be linked into the application as object files: inside a static
// library the linker has no reason to pull them in over the HAL's own weak
// defaults, and no frame would ever be received. USE_HAL_CAN_REGISTER_CALLBACKS
// must be 0. Stm32BxCan finds which instance a handle belongs to.
extern "C" {

void HAL_CAN_RxFifo0MsgPendingCallback(CAN_HandleTypeDef* hcan) {
    Stm32BxCan::onRxPending(hcan, CAN_RX_FIFO0);
}

void HAL_CAN_RxFifo1MsgPendingCallback(CAN_HandleTypeDef* hcan) {
    Stm32BxCan::onRxPending(hcan, CAN_RX_FIFO1);
}

void HAL_CAN_TxMailbox0CompleteCallback(CAN_HandleTypeDef* hcan) { Stm32BxCan::onTxComplete(hcan); }
void HAL_CAN_TxMailbox1CompleteCallback(CAN_HandleTypeDef* hcan) { Stm32BxCan::onTxComplete(hcan); }
void HAL_CAN_TxMailbox2CompleteCallback(CAN_HandleTypeDef* hcan) { Stm32BxCan::onTxComplete(hcan); }

void HAL_CAN_ErrorCallback(CAN_HandleTypeDef* hcan) {
    Stm32BxCan::onError(hcan);
}

} // extern "C"
