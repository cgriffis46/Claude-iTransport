// The simulated HAL's knobs (stm32_hal_sim.cpp).
#pragma once
#include <stdint.h>
extern uint32_t g_simMs;      // the world's ms; HAL_GetTick() never falls behind it
extern uint32_t g_simPclk;    // what HAL_RCC_GetPCLK1Freq() returns
extern int g_mspInits, g_mspDeInits;
