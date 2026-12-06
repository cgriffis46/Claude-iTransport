# b_l475e_iot01a_bringup: the B-L475E-IOT01A's Wi-Fi

Brings up the board's Wi-Fi module (an Inventek ISM43362, eS-WiFi, on SPI3)
on FreeRTOS, one step at a time, and says on the log what each step found:
the module (reset, prompt, firmware, MAC), joining the network, the address
the module's own DHCP got, a DNS lookup, then the echo service on port 7 for
`iNetTransport/tools/net_bringup.py`.

```
xWifi                     (iNetTransport/hw/freertos: sockets, xClient, the driver thread)
  -> eswifi::Ism43362     (iNetTransport/ism43362: the module's AT commands, non-blocking)
  -> Stm32EsWifiSpiBus    (iNetTransport/hw/stm32: SPI3 16-bit words, CS, RSTN, WAKEUP, READY)
```

Status: built here (xPack GCC 14, ST's L4 HAL, FreeRTOS 10.3.1 and 10.6.2),
**not run on the board yet**. The driver and the bus are tested on the PC
against a simulated module (`Ism43362_test`, `Stm32EsWifiSpiBus_test`), and
ST's own es_wifi.c runs against the same simulation (`Ism43362Ref_test`).
Inventek's command reference wasn't read: the commands, pins and SPI framing
are from ST's es_wifi.c / es_wifi_io.c and Zephyr's eswifi driver.

## Build

Needs `arm-none-eabi-gcc` on `PATH` and ST's STM32CubeL4 package (found in
`~/STM32Cube/Repository`, or give `-DSTM32CUBE_L4_DIR=...`), which has the
HAL, CMSIS and FreeRTOS (Middlewares/Third_Party/FreeRTOS/Source).

1. Copy `Core/Inc/wifi_secrets.h.example` to `Core/Inc/wifi_secrets.h` and
   put your network in it (git-ignored). A 2.4 GHz WPA/WPA2 network.
2. Build:

```
cmake -S . -B build -G "Unix Makefiles"
cmake --build build
```

`build/b_l475e_iot01a_bringup.bin`: about 38 KB of flash, 58.8 KB of RAM
(48 KB of it the FreeRTOS heap).

Options: `-DWIFI_SSID=... -DWIFI_PASS=...` instead of the file;
`-DWIFI_SPI_PRESCALER=SPI_BAUDRATEPRESCALER_32` for SPI3 at 2.5 MHz instead of
10 MHz; `-DWIFI_WAKE_HIGH=ON` to drive WAKEUP high (see below). The parts of
the package can be given one by one (`-DSTM32_HAL_DIR`, `-DSTM32_CMSIS_DIR`,
`-DSTM32_DEVICE_DIR`, `-DFREERTOS_DIR`, `-DCMSIS_RTOS2_INCLUDE_DIR`); a newer
`stm32_mw_freertos` (10.6.2) wants CMSIS's own `cmsis_os2.h`.

With FreeRTOS before 10.5.0 (the package's 10.3.1) services.cpp warns that a
freed client thread's stack isn't cleared (`configHEAP_CLEAR_MEMORY_ON_FREE`).

## Run

1. Plug the ST-LINK USB (CN7) into the PC and drag the `.bin` onto the
   `DIS_L4IOT` drive.
2. Open the ST-LINK's virtual COM port at 115200 8N1 and press reset. What
   to expect (the steps, not real numbers):

```
[    0.010] === iNetTransport bring-up: B-L475E-IOT01A Wi-Fi (ISM43362) ===
[    0.010] SYSCLK 80 MHz, LSE running (MSI trimmed), reset cause: reset pin
[    0.011] [wifi] ISM43362 on SPI3 at 10000 kHz, 16-bit words: CS PE0, RSTN PE8, WAKEUP PB13 low, READY PE1
[    0.6..] [wifi] module ready in ... ms: firmware (I?'s field), MAC ..:..:..:..:..:..
[    ....] [wifi] joining "your-network"...
[    ....] [wifi] joined in ... ms, RSSI -50 dBm
[    ....] [wifi] address 192.168.1.23/24, gateway 192.168.1.1, dns 192.168.1.1 (the module's DHCP)
[    ....] [wifi] DNS: pool.ntp.org is ...
[    ....] [wifi] services: echo :7, 3 clients at once
[   10.0.] [stats] up 10 s, heap free ... (lowest ...)
```

3. From the PC, on the same network:

```
python3 iNetTransport/tools/net_bringup.py 192.168.1.23 --wifi --clients 3
```

When a step fails the log says what to look at. READY (PE1) never rising
means the module isn't running; READY rising but nothing answered points at
SPI3 or its speed.

## What isn't known

- **WAKEUP (PB13)**: ST's es_wifi_io.c drives it low, Zephyr's devicetree
  calls it active high and drives it high. Low by default; if the module
  never answers, try `-DWIFI_WAKE_HIGH=ON`.
- **SPI speed**: ST runs 10 MHz ("up to 20"), Zephyr 2 MHz.
- **Reading**: a word at a time while READY stays high, 0x0000 sent (Zephyr
  sends nothing, ST its buffer's old bytes); how fast READY falls after the
  last word, and whether MOSI matters while reading, weren't checked.
- **Time**: the module gives none (no SNTP command was found), so there is
  no time on the log.
- The other SPI3 devices: the SPIRIT1 (SPSGRF) is shut down (SDN high) and
  the SPBTLE-RF held in reset, both deselected, so neither drives MISO.
  Sharing SPI3 with them (the simulated ISS merged in) needs a bus mutex and
  the data size switched per transfer, not written yet.
- The board's schematic wasn't read: the pins are ST's example's and BSP's.
