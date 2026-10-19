// The HAL functions stm32l4xx_hal_can.c and the driver call from outside
// it, for the host test, and the CubeMX MSP hooks an application provides.
#include "stm32l4xx_hal.h"
#include "stm32_hal_sim.h"

static CAN_TypeDef s_unusedCan1;               // only for the HAL's "#if defined(CAN1)"
CAN_TypeDef* const g_simCan1 = &s_unusedCan1;

uint32_t g_simMs = 0;
uint32_t g_simPclk = 80000000u;
int g_mspInits = 0, g_mspDeInits = 0;

// Never behind the world's ms, and a tick on every 8 calls, so the HAL's
// busy-waits (CAN_TIMEOUT_VALUE) end even when the simulated peripheral
// never answers.
static uint32_t s_halTick = 0, s_calls = 0;
extern "C" uint32_t HAL_GetTick(void) {
	if (s_halTick < g_simMs) s_halTick = g_simMs;
	if ((++s_calls & 7u) == 0) ++s_halTick;
	return s_halTick;
}

extern "C" uint32_t HAL_RCC_GetPCLK1Freq(void) { return g_simPclk; }

extern "C" void HAL_CAN_MspInit(CAN_HandleTypeDef* hcan) { (void)hcan; ++g_mspInits; }
extern "C" void HAL_CAN_MspDeInit(CAN_HandleTypeDef* hcan) { (void)hcan; ++g_mspDeInits; }
