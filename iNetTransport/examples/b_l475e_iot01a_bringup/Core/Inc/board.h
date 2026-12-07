/*
 * board.h — clocks and peripherals of the B-L475E-IOT01A, set up by hand
 * (what CubeMX would generate), so this firmware needs no CubeMX project.
 */
#ifndef BRINGUP_BOARD_H
#define BRINGUP_BOARD_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

void board_clock_init(void);     /* 80 MHz from MSI + PLL, MSI trimmed by the LSE when it runs */
void board_init(void);           /* GPIO, SPI3 (16-bit), USART1, EXTI1, QUADSPI */
int  board_qspi_ok(void);        /* HAL_QSPI_Init passed */
int  board_lse_ok(void);
uint32_t board_spi_hz(void);     /* SPI3's clock */
int  board_rng_init(void);       /* the RNG (40 MHz from PLL Q), for TLS; 0 if it didn't start */
const char *board_reset_cause(void);

#ifdef __cplusplus
}
#endif

#endif /* BRINGUP_BOARD_H */
