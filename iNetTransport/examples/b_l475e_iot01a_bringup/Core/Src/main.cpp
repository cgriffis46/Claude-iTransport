/*
 * main.cpp — the B-L475E-IOT01A Wi-Fi (ISM43362) bring-up firmware.
 * See README.md for building, flashing and reading the log.
 */

#include "main.h"
#include "cmsis_os2.h"
#include "board.h"
#include "log.h"

void bringup_start();

int main(void) {
	HAL_Init();
	board_clock_init();
	board_init();
	log_init();

	osKernelInitialize();
	bringup_start();
	osKernelStart();

	panic("scheduler returned");
}
