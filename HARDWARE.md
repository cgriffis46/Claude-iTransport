# Parts on hand

This file lists the parts the owner has on the bench whose drivers are not
written yet, or are written but have not run on the part. When a driver runs
on its part, move the part to "Run on hardware" and note the date and board.

First test board: NUCLEO-L432KC (FreeRTOS).

Addresses and bus details are general knowledge from the parts' usual
datasheets and Adafruit's guides. None of them has been checked against a
datasheet here yet. Each driver's notes in CLAUDE.md will say what was
checked.

## Drivers to write

| Part | Board | What it is | Bus | Driver | Order |
| --- | --- | --- | --- | --- | --- |
| SCD30 | Sensirion module (Adafruit 4867 if it's the breakout) | NDIR CO2 with temperature and humidity | I2C 0x61 (100 kHz at most, stretches the clock) or Modbus RTU (SEL high, 19200) | none (STM32_Static_Lib_Src's `STM32L4xx_SCD30_Static_Lib` has an empty class only) | 2 |
| AS7262 | Adafruit 3779 | 6-channel visible spectral sensor | I2C 0x49, with a virtual register interface behind 3 physical registers; or UART AT commands | none | |
| Si5351A | Adafruit 2045 | clock generator, 3 outputs, 25 MHz crystal | I2C 0x60 | none | |
| MCP4725 | Adafruit 935 | 12-bit DAC with EEPROM | I2C 0x62 or 0x63 (A0) | none | |

## Written, not run on the part

| Part | Board | Driver | State |
| --- | --- | --- | --- |
| VS1053B | Adafruit 1381 (breakout with microSD) | `iAudio/vs1053` (`vs1053`, `xvs1053`), 2026-12-15 | plays MP3/Ogg from an `iAudioSource`, sine test; checked on a simulated chip against VLSI's datasheet v1.20 and Adafruit's schematic. Needs the L432KC pins (XCS, XDCS, SDCS, DREQ, XRESET) and an SD card driver for files |
| BNO085 | Adafruit 4754 | `isensor/bno085` (`xBNO085`) | a UART-SHTP framer only: no SHTP header, channel or report parsing, nothing sent |

## I2C addresses on one bus

- The Si5351A (0x60) and the MPL3115A2 (0x60) can't share a bus.
- The SCD30 (0x61) and the MCP4725 (0x62/0x63) sit next to each other and
  don't collide.
