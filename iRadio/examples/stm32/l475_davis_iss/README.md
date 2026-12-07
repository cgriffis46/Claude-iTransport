# l475_davis_iss: a simulated Davis ISS on a B-L475E-IOT01A

The board's SPSGRF-915 module (an ST SPIRIT1) transmits as a Davis Vantage
Pro2 Integrated Sensor Suite: the VP2 packet sequence, on the US hop table,
at the station's interval ((41 + ID - 1) / 16 s; 2.5625 s for ID 1). A
Davis console set to receive that transmitter ID should find it and show
its made-up weather.

```
IssTransmitter (iRadio/davis: packets, sequence, gusts, hops)
  -> IssSender  (the schedule, timed by the RTC on the 32.768 kHz crystal)
  -> spirit1<>  (iRadio/spirit1, SPI3)
```

Bare metal, one loop, no RTOS. Status: run on the board and heard by a
Vantage Vue console (2026-12-06): wind, rain, temperature and humidity shown
as sent. The same chain is tested on the PC: `davis_iss_e2e_test`
sends through a simulated SPIRIT1 to `davis_rfm69` on a simulated RFM69,
which finds the station and hears every packet, decoded right.

## Build

Needs `arm-none-eabi-gcc` on `PATH` and ST's STM32CubeL4 package (found in
`~/STM32Cube/Repository`, or give `-DSTM32CUBE_L4_DIR=...`).

```
cmake -S . -B build -G "Unix Makefiles" -DISS_TX_ID=1
cmake --build build
```

`build/l475_davis_iss.bin`: about 37 KB of flash, 9.5 KB of RAM.

## Run

1. Plug the board's ST-LINK USB (CN7) into the PC: a drive called
   `DIS_L4IOT` appears. Drag `l475_davis_iss.bin` onto it; the ST-LINK
   programs it and resets the board.
2. Open the ST-LINK's virtual COM port at 115200 8N1 (PuTTY, or the
   CubeIDE/Arduino serial monitor). Press the black reset button to see
   the start (the numbers here are only an illustration):

   ```
   l475_davis_iss: Davis VP2 ISS, transmitter ID 1, US band, 16384 ticks/s from the LSE crystal
   12 radio: SPIRIT1 part 0x01 version 0x30, at 902419338 Hz
   1015 tx 1 ch 0 902419338 Hz: 80 ...
   ```

   A line for every packet (time in ms, count, channel, frequency, the 10
   bytes of the packet as Davis decoders print them, CRC included), and a stats line every minute. LED2 (green)
   blinks with each packet.
3. On the console: Setup (press DONE and the down arrow together), go to
   the transmitter screen, set the ID the firmware sends (1 by default) to
   ON as an ISS, and leave Setup. Reception can take a few minutes. The
   console's reception diagnostics screen (TEMP and HUM together) shows the
   packets heard and missed.

**Use a transmitter ID your real ISS doesn't use.** Two stations on one
ID confuse the console.

## What it sends

Temperature and humidity: the board's own HTS221 (I2C2), read once a second.
Until it has a reading, or while it has failed, the packets say "no sensor"
and the console shows dashes. The log has a line `HTS221: ... C = ... F, ... %
RH sent` every minute. The sensor sits on the board a few cm from the MCU and
the radio, so it reads the board's air: expect it a little warm, and the
humidity a little low, against a thermometer in the room. On the first run
it read 83.5 F and 24.8 % while the console read 81 F and 27 % indoors. That
is the same dew point: about 2.5 F of the board's own heat.

The board has no anemometer, rain gauge, UV or solar sensor, so by default
those go out as "no sensor" (the console shows dashes for wind and no rain).
`-DISS_DEBUG=<level>` makes them up, to test a console (`weather()` in
`Core/Src/main.cpp`; the start line in the log names the level):

| `ISS_DEBUG` | What is made up |
| --- | --- |
| 0 (default) | nothing: the HTS221's temperature and humidity only |
| 1 | wind 2 to 18 mph turning a degree every 10 s, a rain tip (0.01") every 3 minutes, UV 3.2, solar 100 to 800 W/m2 |
| 2 | level 1, with fixed temperature, humidity and wind: 50.0 F, 30 % RH, 10 mph from 90 degrees |
| 3 | level 1, with a sweep: 30/50/70/90 F, 20/40/60/80 % RH, 5/10/15/20 mph from 90 degrees, 5 minutes each, repeated |

`ISS_SWEEP` and `ISS_FIXED_WEATHER` are gone (levels 3 and 2); CMake stops if
either is ON (in an old build folder's cache too: `-UISS_SWEEP
-UISS_FIXED_WEATHER`).

A made-up rain tip count adds to the console's rain totals: clear them on the
console after a test at level 1 or above.

## The board

From ST's SubGhz example (STM32CubeL4
`Projects/B-L475E-IOT01A/Applications/SubGhz`) and BSP, not the schematic:
SPI3 (PC10 SCK, PC11 MISO, PC12 MOSI, 5 MHz, mode 0), CS PB5, SDN PB15, the
SPIRIT1's GPIO3 as nIRQ on PE5 (falling edge), the 50 MHz crystal; USART1
on PB6/PB7 to the ST-LINK; LED2 PB14; I2C2 (PB10 SCL, PB11 SDA, 100 kHz) to
the HTS221 at 0x5F. The CPU runs at 80 MHz from the MSI,
trimmed by the LSE. The RTC runs on the LSE at 16384 ticks/s. If the LSE
doesn't start, the log says so and the LSI runs the RTC: the intervals are
then off by up to a few percent, and the console may not follow.

A watchdog of about 4 s is fed by the loop.

## Not verified

- A VP2 console; a Vue console has heard it (wind, rain, temperature, humidity right).
- Whether a console accepts the packets as they are made. The packet
  layout, sequence and framing are from DeKay's notes and VPTools
  (`DavisIss.h` says which). The deviation of 9.9 kHz is what RFM69
  receivers use.
- The SPSGRF's 50 MHz crystal error: it moves the carrier by its ppm
  (20 ppm is 18 kHz at 915 MHz). That is fine for the PC test's RFM69 model
  (it allows 2 kHz). Whether a console's receiver allows it is unknown.
- The SPIRIT1's registers are set as ST's library sets them.
  `spirit1_ref_test` runs ST's own `spsgrf.c` on the same simulated chip.
  ST's datasheet wasn't read.
- Radio rules: 902 to 928 MHz frequency hopping at about 11.6 dBm (ST's
  PA curve), as a Davis ISS does. The module's certification covers ST's
  own use of it; check what applies where you run it.
