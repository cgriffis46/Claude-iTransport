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
int  board_spi1_init(void);      /* SPI1 on the Arduino header (D13 PA5 SCK, D12 PA6 MISO, D11 PA7 MOSI,
                                    D10 PA2 CS), 8-bit, mode 0, 10 MHz: the FRAM; 0 if it failed
                                    (only with PLC_RETAIN_STORE=FRAM) */
int  board_rng_init(void);       /* the RNG (40 MHz from PLL Q), for TLS; 0 if it didn't start */
const char *board_reset_cause(void);
int  board_i2c2_init(void);      /* I2C2 (PB10/PB11, 100 kHz): the HTS221 and LPS22HB; 0 if it failed */

/* The RTC, on the LSE (else the LSI): UTC seconds since 1970, 2000..2099.
 * Not thread safe: clock.cpp serialises. */
int  board_rtc_init(void);       /* 0 if it didn't start */
int  board_rtc_ok(void);
int  board_rtc_set(void);        /* set from a server since the backup domain last started */
int  board_rtc_read(uint32_t *utc);
int  board_rtc_write(uint32_t utc);   /* and marks it set; 0 if it failed or utc is outside 2000..2099 */

#ifdef __cplusplus
}
#endif

#endif /* BRINGUP_BOARD_H */
