# CLAUDE.md

## The Three Laws of Firmware

1. Firmware may not injure a human being or, through inaction, allow a
   human being to come to harm. Never optimistically safe: boot latched
   unsafe, off is safe, going unsafe is immediate and ungated.
2. Firmware must obey the orders of its owner, except where such orders
   would conflict with the First Law. Returning to safe needs an
   explicit action; ask before a significant design fork.
3. Firmware must protect its own existence as long as such protection
   does not conflict with the First or Second Law. Never block, never
   spin, every wait has a timeout, and the watchdog is fed by progress.

0. (Zeroth Law) No vendor header shall pass beyond hw/<platform>.

Non-blocking, asynchronous embedded drivers for STM32 (and Arduino /
Linux), written in C++ and tested on a PC. Owner: cgriffis46.
Targets: STM32 with FreeRTOS first (the F207 as the central zone
controller or PLC: tag server and web UI; the safety relay possibly on a
smaller STM32; the L432KC as a sensor/transmitter node), Pico, and the
nRF52840 under Zephyr (a RAK4631 radio node); later a KR260 as a zone
controller (CIP and OPC-UA) and an RPi5 with ROS2.

## Working principles

Carried over from the original sensor_fw design sessions; keep applying them.

1. Verify against the real thing (datasheets, ODVA specs, the real
   vendor headers) and say plainly what is not verified. Anything taken
   from general knowledge is labelled so in a comment. Stub headers hid
   two real bugs once (a missing `lwip/tcpip.h`, no `std::mutex` on the
   ARM toolchain), so STM32 checks compile against the real headers.
2. Abstract interface, platform-specific implementation (`iTransport`,
   `Safe`, `SafeInput`, `SafeOutput`, `EventQueue`).
3. Inject, don't own: composing classes hold references or pointers to
   objects owned elsewhere, with the lifetime documented.
4. Never optimistically safe: an empty zone is unsafe, disagreeing
   channels are unsafe, boot is latched unsafe. Safety decisions go
   through `SafeInterlock`, never `GetSafe1State()`/`GetSafe2State()`.
5. Going unsafe is immediate and ungated; returning to safe needs an
   explicit action.
6. Explicit over convenient (`addMember()` needs a name and a code;
   `LightCurtain` needs two inputs).
7. Callbacks and output writes fire on real transitions, not every poll.
8. Processing is explicit and polled (`poll()`, `EvaluateSafe()`,
   `processEvents()` are called by the owner), not hidden async.
9. Off is safe (de-energize to trip).
10. Little-endian on the wire (CIP's order).
11. No dynamic allocation in embedded core classes where practical;
    exceptions are noted.
12. When a design fork is significant, describe it and ask before building.

## Layout

```
iTransport/itransport/   transports: the seam between "how we talk to a chip"
                         and "what the chip means"
isensor/                 sensor base classes and one folder per sensor driver
iNetTransport/           network interfaces (W5500 Ethernet, ESP-AT Wi-Fi,
                         ATWINC1500 and ISM43362 Wi-Fi, lwIP or OS sockets, DHCP, DNS, SNTP), MQTT and HTTP
                         clients (MQTT over TLS to AWS IoT), a web server that serves files, and
                         storage/ for them (SPI and QSPI flash + LittleFS, FatFs);
                         HTTPS and logins, a captive portal's parts, provision/
                         (the setup AP's rules) and hw/esp32 (ESP-IDF's Wi-Fi, NVS)
                         and a Modbus TCP server (reads only, modbus/)
iDisplay/                displays (SSD1306) and a GUI: screens, menus,
                         fields, buttons, a CMSIS-RTOS2 GUI task
iRadio/                  radios: the Davis ISS receiver on an RFM69 or an
                         RFM95W (FSK), with a FreeRTOS task (queues, stream
                         buffer); the
                         RFM95 (SX1276) and SX1262 (SX126x) LoRa radios;
                         a LoRaWAN Class A MAC; a MeshCore node; examples
                         for the RAK4631 (Zephyr) and RAK11310 (Pico SDK);
                         a simulated Davis ISS on a SPIRIT1 (the
                         B-L475E-IOT01A's SPSGRF), with its firmware
iCan/                    CAN: the iCan interface, the MCP2515 over SPI and
                         an STM32's own bxCAN through ST's HAL
iAuth/                   users and passwords shared by the terminal and the
                         web server: PBKDF2 a step at a time, the user table
                         and its stored blob, logins, lockout
iWeather/                a weather station's own logic: rain/ (the tipping-
                         bucket gauge: debounce, rate, a monthly tip log on
                         LittleFS, MeshCore reports, the gateway's totals); wind/
                         (the RS485 vane on a Modbus master, vector means)
iMicroPython/            MicroPython (v1.24.1's embed port) as the PLC's
                         interpreter: precompiled user programs in an RTOS
                         thread, the tags through the `plc` module
iVision/                 the vision node (a Raspberry Pi with a camera, later a
                         Hailo): 1D and QR codes read by ZXing-C++, sent to AWS
                         IoT Core over MQTT and mutual TLS
```

safeTransport (the Safe interface, safety devices and zones, the safety
relay link, the networked e-stop and lockout/tagout, contactor
monitoring, CIP Safety CRCs) has its own repository,
cgriffis46/safeTransport, with its own CLAUDE.md. It builds on this one
(itransport, iNetTransport's `NetSockets.h`, iRadio's `AesCmac.h`) from a
checkout next to it: when changing those, run its tests too.

Each module has the same shape: `inc/`, `src/`, `lib/` (build output,
git-ignored), and `hw/<platform>/{inc,src}` for stm32, freertos,
arduino, linux, rp2040, zephyr and esp32. Sources use flat `#include "Foo.h"`; each folder's
`CMakeLists.txt` puts the right `inc/` folders on the include path.

### itransport
- `ISensorTransport` (register and command access: `writeReg`,
  `writeRegs`, `readRegs`, `writeBytes`, `readBytes`, `isBusy`,
  `lastOpFailed`, `checkDevice`). Every call only *starts* a transfer.
- `iTransport` (byte streams, e.g. UART), `iTransportOneWire`,
  `iBlockTransport` (SPI block/DMA, used by the W5500).
- Bus classes: `BusTransport`, `I2CTransport`, `SPITransport`,
  `SpiBlockTransport`, `I2cBlockTransport`, `OneWireUartTransport`.
- `I2cBlockTransport` (2026-12-17, for the VL53L7CX): an `iBlockTransport`
  over I2C, the header a 1 or 2 byte index sent MSB first. A write is one
  transfer (`halMemWrite()`: the index, then the caller's buffer, straight
  from flash); a read is the index (`halMasterTransmit()`), a STOP, then
  `halMasterReceive()` started from the first's completion
  (`ContinueTransfer()`), as ST's VL53L7CX datasheet (DS13865 Rev 8, figures
  13 and 15) draws it, not a repeated start; the bus mutex held across both.
  Header 0: the data alone; a write without data: the index alone. Longer
  headers refused. `hw/stm32/Stm32HalI2cBlockTransport`
  (`FreeRtosTransport<I2cBlockTransport>`, `(hi2c, addr7, mutex)`):
  `HAL_I2C_Mem_Write_IT` (16 or 8 bit index), `HAL_I2C_Master_Transmit_IT`,
  `HAL_I2C_Master_Receive_IT`, finished by `Stm32I2CItCallbacks.cpp` (found
  by handle, so it shares a bus and mutex with `Stm32HalI2CTransport`s).
  That a Receive_IT may start inside the TX complete callback is general
  knowledge of ST's HAL. `i2c_block_transport_test`. Compiled (with
  vl53l7cx) for Cortex-M4F against ST's L4 HAL headers, gnu++14 -Os, no
  warnings; not run on a chip.
- `DebugLog.h` / `src/DebugLog.cpp`: the debug log and debug pins for
  testing on hardware (see "Debugging on hardware" below).
- `iClock` (`inc/iClock.h`): a free running counter (`ticksPerSecond()`,
  `now()`, ISR-safe). `hw/stm32/Stm32RtcClock`: the RTC (LSE) as one,
  `PREDIV_S + 1` ticks a second, from SSR/TR/DR read with interrupts
  masked; `timestamp()` converts the RTC_TS timestamp unit's latch. Host
  test against `test/stub_hal_rtc/`.
- `hw/freertos/FreeRtosTransport<TBus>`: CMSIS-RTOS2 mutex and thread
  flags, shared by I2C/SPI/1-Wire.
- `hw/stm32/`: `Stm32HalI2CTransport`, `Stm32HalSPITransport`,
  `Stm32HalSpiBlockTransport`, `Stm32HalUartTransport`,
  `Stm32HalOneWireTransport` (`Stm32HalSpiBlockTransport` zeroes a read's
  buffer first: ST's full-duplex receive transmits the buffer itself, and
  an ATWINC1500 takes those bytes as commands; `stm32_spi_block_transport_test`
  on `test/stub_hal_spi/`), and the HAL interrupt callbacks
  `Stm32{I2C,Spi,Uart}ItCallbacks.cpp`. These callbacks override the
  HAL's weak ones, so they must be compiled into the application, never
  pulled from a static library. The STM32 headers include the
  application's CubeMX `main.h`.
- `hw/rp2040/` (Raspberry Pi Pico and Pico 2: the RP2040, and the RP2350
  on its Arm or RISC-V cores; Pico SDK, no RTOS needed):
  `PicoI2CTransport` (an interrupt-driven state machine on the I2C
  controller's 16 entry FIFOs: register byte, repeated start, reads,
  NACK through TX_ABRT, finished on STOP_DET), `PicoSPITransport` (two
  DMA channels a transfer, finished by the DMA interrupt, GPIO
  chip-select), `PicoSpiBlockTransport` (an `iBlockTransport` for the
  SX126x: `SpiBlockTransport`'s header then data, each part one DMA
  transfer, the data started from the header's interrupt, chip-select
  low across both, 0x00 sent while reading; the RAK11310's radio). Both
  SPI transports run on `PicoSpiDma` (the two channels, a fill byte, one
  shared handler per DMA line, completion by bus handle), `PicoUartTransport` (the `iTransport` stream: RX from
  the UART interrupt, TX by DMA). Each installs its own shared
  interrupt handler, so there is no callbacks file. `PicoSyncTransport<TBus>`
  takes an optional `mutex_t*` for a bus used from both cores, tried
  but never waited on. Host test `test/rp2040/pico_transport_test.cpp`
  runs them over a simulation of the RP2040 peripherals behind
  stand-in Pico SDK headers (`test/rp2040/sim/`, where an `SpiStream`
  device follows chip-select edges from `gpio_put()`, so a header and a
  data block are one frame); built again with
  `SIM_RP2350` as `pico_transport_test_rp2350`. Size per-chip tables
  from the SDK's `NUM_DMA_CHANNELS`/`NUM_DMA_IRQS`/`NUM_I2CS`/`NUM_UARTS`
  (12/2 DMA on the RP2040, 16/4 on the RP2350), never a literal.
- `hw/zephyr/` (Zephyr, checked against v4.4.2): `ZephyrSpiBlockTransport`,
  an `iBlockTransport` on `spi_transceive_cb()` (`CONFIG_SPI_ASYNC`):
  header and data as one two-buffer transfer under the devicetree's
  chip-select, done in the SPI interrupt, with an `onDone(ctx)` hook
  given to the constructor (a driver inherits its transport) to wake the
  thread, and an optional `k_sem` per bus taken without waiting (Zephyr's
  own bus lock would wait for ever). No SENSOR_FW_HARDWARE value: the
  Zephyr application compiles the source (see
  `iRadio/examples/zephyr`). Host test `test/zephyr/zephyr_spi_block_test`
  behind stand-in Zephyr headers (`test/zephyr/sim/`). No Zephyr I2C,
  UART or `ISensorTransport` SPI yet.

- `hw/linux/rtos/` (`linux_rtos`, Linux only; the owner's plan,
  2026-12-14: a Raspberry Pi as the central SCADA pulling data off many MCU
  nodes, with the MCUs' code): FreeRTOS's API (tasks, notifications, queues,
  semaphores, mutexes, stream and message buffers, event groups, heap,
  critical sections) and CMSIS-RTOS2 (ARM's `cmsis_os2.h` V2.1.3, as
  `hw/esp32`'s shim covers it) on pthreads, a thread per task on every core,
  a mutex and condition variable per object. FreeRTOS V10.5.1's rules
  (stream buffer trigger levels and partial sends, a reset refused while a
  task waits, 4 bytes a message, event bits cleared after every satisfied
  waiter wakes, a mutex given only by its holder); 1 ms ticks of
  CLOCK_MONOTONIC wrapping at 32 bits; threads made after
  `osKernelInitialize()` wait for the start; `osKernelStart()` returns after
  `linuxrtos_request_stop()` (SIGTERM). Differences (`README.md`):
  priorities ignored, "FromISR" calls are the non-blocking ones, a critical
  section is one process-wide recursive mutex, ending another thread takes
  effect at its next blocking call (pthread_exit, unwinding), stacks
  max(64 KiB, 4x asked) and at least PTHREAD_STACK_MIN (128 KiB on aarch64),
  high-water marks in whole pages by `mincore()` (each thread drops the
  reused pages below it at start), a bounded heap (64 MiB unless
  `linuxrtos_set_heap_size()`) zeroing what's freed. `linux_rtos_test` (276;
  12 breaks tried, 11 caught, 1 didn't build) and `linux_rtos_tsan_test`;
  iNetTransport's `*_linux` tests (xNet, xMqtt, xHttpClient,
  SocketNetDevice on this layer instead of `test/stub`), TSan clean.
  Cross-built with Ubuntu's `g++-aarch64-linux-gnu` and run under
  `qemu-aarch64 -L /usr/aarch64-linux-gnu`: all pass. Not run on a Pi.
- `hw/esp32/` (ESP-IDF, checked against v5.3.2): `EspIdfUartTransport`,
  an `iTransport` on ESP-IDF's UART driver for any ESP32 (C6, S3, C3...).
  Installed without a TX ring buffer (`uart_write_bytes()` with one can
  wait for ever: its free-size count is data bytes, the ring's items
  carry headers); `write()` copies into a FreeRTOS queue without waiting
  (128 bytes at most, DebugLog's and xTerminal's pieces; false when full)
  and a writer task calls
  `uart_write_bytes()`. A reader task waits for the first byte, takes
  what else is buffered, and hands bytes to the sink (from a task, not an
  interrupt: the driver has no per-byte callback). `pumpRx()`/`pumpTx()`
  are the tasks' loop bodies, public for the test. ESP-IDF stacks are in
  bytes (`portSTACK_TYPE` is `uint8_t`). UART counts from ESP-IDF's
  `soc_caps.h`: ESP32 3, S3 3, C3 2, C6 2 HP + 1 LP. No SENSOR_FW_HARDWARE
  value: the ESP-IDF application compiles the source (safeTransport's
  `examples/esp32/wifi_estop`). Host test `test/esp32/esp32_uart_test`
  behind stand-in ESP-IDF headers (`test/esp32/sim/`). ESP-IDF here: v5.3.2
  cloned from GitHub with its submodules, the RISC-V toolchain from
  GitHub releases (`idf_tools.py install`), and its Python packages from
  PyPI with `pip install -r tools/requirements/requirements.core.txt`
  (dl.espressif.com, and so its own PyPI mirror, is blocked here; set
  `IDF_PYTHON_CHECK_CONSTRAINTS=no` and `IDF_COMPONENT_MANAGER=0`).
  The Xtensa toolchain (`idf_tools.py install xtensa-esp-elf`, GCC
  esp-13.2.0_20240530) builds for the S3; `idf_tools.py export` fails
  while other tools are missing, so put its `bin` on `PATH` by hand.
  Espressif's QEMU (`idf_tools.py install qemu-xtensa`, needs the
  `libslirp0` package) has an `esp32s3` machine with UARTs, GPIO and
  USB-Serial-JTAG but no I2C controller; `esptool merge_bin
  --fill-flash-size 2MB @flash_args` makes its flash image.
- `hw/esp32/` also: `EspIdfI2CTransport` (an `ISensorTransport`, the
  `Stm32HalI2CTransport` constructor shape: bus, 7-bit address, mutex) on
  `EspIdfI2CBus`, which owns ESP-IDF's `i2c_master` bus and a worker task.
  hal*() only queues the transfer (a queue of one; the transport holds the
  bus mutex until it lands); the worker runs ESP-IDF's blocking call and
  ends it with `BusTransport::onTransferComplete(bus, failed)`, waking the
  driver's thread through `FreeRtosTransport`'s flag. ESP-IDF ends every
  transfer within `xferTimeoutMs` (50) and resets its own state machine
  after a timeout; it logs each NACK as an error ("i2c.master"). Device
  handles per address made on first use (16). Blocking `probe()`,
  `readRegs()`, `write()`, `read()`, `reset()` for a scan, with the mutex
  held. `pump()` is the worker's loop body, public for the test.
  `esp32_i2c_test` (stand-ins `sim/driver/i2c_master.h`, `sim/freertos/semphr.h`,
  and `SimCmsis.h` defining ARM's real cmsis_os2.h calls single threaded).
- `hw/esp32/src/EspIdfCmsisOs2.cpp` with ARM's `cmsis_os2.h` (V2.1.3,
  Apache-2.0, unchanged, in `hw/esp32/inc`): CMSIS-RTOS2 on ESP-IDF's
  FreeRTOS, what this codebase calls (kernel, threads, thread flags,
  delays, mutexes, message queues, timers); anything else fails to link.
  Ticks are FreeRTOS ticks: an application running the drivers sets
  `CONFIG_FREERTOS_HZ=1000`. Stack sizes in bytes (divided by
  `sizeof(StackType_t)`, 1 on ESP-IDF). Priorities CMSIS / 4 (Normal 6).
  Thread flags are the notification value at the last index (set
  `CONFIG_FREERTOS_TASK_NOTIFICATION_ARRAY_ENTRIES=2` to keep them off
  index 0); a wait reads the value first and blocks only if unsatisfied
  (FreeRTOS's notify-wait blocks while nothing is pending, even with the
  bits set) and clears only on success. A plain mutex released by a
  non-holder returns osErrorResource (FreeRTOS asserts). No static
  allocation. `esp32_cmsis_os2_test` (`-DFREERTOS_KERNEL_DIR=<FreeRTOS-Kernel
  V10.5.1>`): FreeRTOS's own kernel on its POSIX port, `test/esp32/kernel/`
  mapping `freertos/...` onto it and standing in for `xPortInIsrContext()`
  (`SimIsr`; task-only calls abort "in an interrupt"). Its threads park
  instead of being deleted: on the POSIX port a deleted task's pthread is
  reaped by the idle task, which deadlocked against a `pthread_create()`
  preempted by the tick about one run in thirty.
- `hw/esp32/inc/EspIdfDebugPort.h`: DebugLog's port (esp_timer ms,
  `portENTER_CRITICAL_SAFE` spinlock, GPIO pins).
- `hw/esp32/` also: `EspIdfOneWireTransport` (`OneWireUartTransport`'s
  slots on an ESP32 UART, for `ds18b20`) on `EspIdfOneWireBus`, which owns
  the UART and a worker task, as `EspIdfI2CBus` does: it flushes, writes,
  reads the echo (`echoTimeoutMs`, 50) and ends it with
  `onUartTxComplete`/`onUartRxComplete` or `onUartError`. Two pins to the
  line: v5.3.2's `uart_set_pin()` makes RX an input, and TX is made open
  drain before it (`gpio_set_direction()` routes the pin back to plain GPIO
  output). (bus, mutex) as `Stm32HalOneWireTransport`. `esp32_onewire_test`
  (`test/esp32/SimOneWireLine.h`, a line with a DS18B20) and isensor's
  `ds18b20_esp32_test`. A worker task must find its queue when it first runs
  (it can preempt `begin()`'s caller): the stand-in's
  `simRtos().onTaskCreate` runs inside `xTaskCreate()` to check that. Booted
  in QEMU in ESP32-xSensor-Library's ESP32-S3 bring-up (2026-12-07): the
  driver retries with no device on the line (QEMU has none).
- `inc/iAnalogInput.h`: an analog input (`read()`: averaged mV, its time,
  sample count, valid; never waits). `hw/esp32/EspIdfAdcScanner`: ADC1
  channels by DMA (continuous mode; `adc_oneshot_read()` spins inside a
  critical section in v5.3.2), averaged per `windowMs`, curve-fitting
  calibration per channel, published with a seqlock; `addChannel()` before
  `begin()`. The S3's pattern channel is 4 bits (ESP-IDF's example masks 3).
  `esp32_adc_test` behind `sim/esp_adc/`.
- `inc/ModbusRtu.h`, `ModbusRtuMaster` (in `sensor_transport`, platform-free):
  a Modbus RTU master on any `iTransport` (an RS485 UART), one per bus,
  shared by its devices through `iModbusMaster` (0x03, 0x04, 0x06; `main(nowMs)`
  polled; answers to an `iModbusListener` from `main()`, the master idle
  first so the listener can chain). It is the transport's sink: a 256 byte
  SPSC ring from the receive interrupt, parsed in `main()`; `setWake()` for
  an RTOS thread. Answer length from the function code and byte count, so
  no 3.5 character timer: the line must be quiet for `interFrameGapMs` (5)
  since the last exchange and the last byte heard (the rest of an answer
  given up on can't pass for the next). `responseTimeoutMs` 100. DE/RE by
  the UART (STM32 RS485 mode, ESP-IDF `UART_MODE_RS485_HALF_DUPLEX`);
  `localEcho` checks and skips the request heard back. `sleepHintMs()`. From
  general knowledge of the Modbus specs (not read here); the CRC checked on
  the published `01 03 00 00 00 0A C5 CD`. `modbus_rtu_master_test`. 1.3 KB
  code (M4F, -Os). Written by a claude.ai session (`isensor_wind`, on its own
  ports) and moved onto `iTransport` here.

### isensor drivers
`aht20 bme280 bme680 bmp280 bmp390 bno085 ds1307 ds3231 DS18B20 HMC6352 hts221 htu21df iaqcore
lps35hw lsm303dlhc mmc56x3 mpl3115a2 PM25 sht31 si7021 ublox_gps mtk3339 teseo vl53l0x vl53l1x vl53l7cx vl53l8cx xgzp6857d`, plus `nmea` (what the
GNSS drivers share), `analog` (probes on an `iAnalogInput`), `SensorBase`/`BMP280Sensor`
(the older style) and `SensorStateMachine`.

GNSS receivers on a UART (`iTransport`): `nmea/` holds what they share,
`ublox_gps/` and `mtk3339/` one driver each, built the same way.
- `nmea/NmeaParser` (pure logic, header-only like the drivers): one character
  at a time, checksum required, GGA RMC GLL VTG GSA GSV ZDA from any
  talker (GP GL GA GB/BD GQ GI GN), NMEA 4.10 fields (RMC nav status,
  GSA system ID, GSV signal ID). Position in 1e-7 degrees by integer
  arithmetic (no float loss, no double); empty fields NAN or invalid. A
  sentence is taken whole or not at all (fields before the satellites
  saved and put back; GSV checks first). Up to 96 characters: u-blox's
  high precision mode goes past NMEA's 82. Proprietary sentences
  (`$PMTK`, `$PGTOP`, `$PUBX`) come back as `Other`, read through
  `address()`/`field()` (valid until the next "$").
- `nmea/ByteRing<N>`: the interrupt -> thread ring both drivers use
  (atomic load/store only).
- `ublox_gps/UbxProtocol.h`: UBX frames, Fletcher checksum, ACK/NAK, `cfgMsg`,
  `cfgRate` (u-blox 6-8) and `ValSet` (CFG-VALSET, RAM layer, u-blox
  9-10). Numbers from Zephyr's and SparkFun's u-blox code, which agree;
  u-blox's PDFs could not be downloaded here.
- `ublox_gps<TTransport>`: the interrupt only fills a 512 byte SPSC
  ring; `main()` splits UBX from NMEA and parses. `ublox_gps_param_t`
  needs `ublox_config_t` (None, Legacy, ValSet): each CFG message waits
  for its ACK (3 tries, 500 ms); NAK or no answer sets `configStatus()`
  and it carries on with the receiver's defaults. Doesn't change the
  baud rate. Silence for `silenceMs` fails (data invalid), then it
  attaches and configures again. `xublox_gps` wakes on each line end
  and every 64 bytes (an ACK has no newline, so the wait state sleeps
  5 ms). About 1.2 KB of RAM an instance.
- Tests: `nmea_parser_test` (published GGA `*47`/RMC `*6A` and the
  quoted UBX "GLL off" `FB 11` / "5 Hz" `DE 6A` as outside checks) and
  `ublox_gps_test` (a simulated generation 8 or 10 receiver: ACK/NAK,
  rates applied, NMEA at the set rate and baud).
- `mtk3339<TTransport>` (MediaTek MT3339: Adafruit Ultimate GPS,
  GlobalTop PA6H/PA1616S, CDTop): `mtk3339_param_t(configure)`; sends
  PMTK314 (sentences; ZDA is field 17), PMTK220 (output, 100-10000 ms)
  and PMTK300 (fix, never under 200 ms: 5 Hz is the chip's limit), each
  waiting for `$PMTK001,cmd,3` (3 tries, 1 s); another flag sets
  `configStatus()` Rejected with `configFlag()`/`configCommand()`, and
  it carries on. `$PMTK010,001` (the module started: settings may be
  gone) makes it configure again. `antennaStatus` sends `$PGCMD,33,1`
  (no answer expected, own buffer) and reads `$PGTOP,11,x` (1 shorted,
  2 internal, 3 external) or CDTop's `$PCD,11,x` (1 internal, 2
  external, 3 shorted). No baud change (PMTK251): RMC+GGA at 5 Hz is
  about the limit at 9600. Commands built without printf (`pmtk::Body`).
  PMTK strings and checksums from Adafruit_GPS (the test checks them),
  PMTK314's field order from Adafruit's CircuitPython GPS docs, the
  PMTK001 flags from MediaTek's manual (3 = success seen in one other
  source only). `mtk3339_test`: a simulated module that ignores input
  while booting, announces itself, applies and ACKs, can answer late.

- `teseo<TTransport>` (ST Teseo III: Teseo-VIC3DA on the X-NUCLEO-GNSS2A1,
  Teseo-LIV3F; 115200 baud on the VIC3DA, 9600 on the LIV3F): `$PSTM`
  commands without a checksum, as ST's X-CUBE-GNSS1 sends them (`Pstm.h`;
  its replies carry one). Setup: `$PSTMGETSWVER` (-> `$PSTMVER`), then
  `$PSTMGETPAR,1201`/`1228` (NMEA message list 0's low/high words, answered
  `$PSTMSETPAR,<cdb>,<value>`; the value read as hex or decimal, since ST's
  code doesn't show its format); only if they differ `$PSTMCFGMSGL,0,1,<low
  hex>,<high hex>`, `$PSTMSAVEPAR`, `$PSTMSRR` (reboot, no answer), wait for
  NMEA, read back: Done or Unverified. One save per attach. `...ERROR` is
  Rejected; no answer in 3 tries NoAnswer, retried every 30 s while NMEA
  flows. Message bits 0x2 GGA, 0x4 GSA, 0x40 RMC, 0x80000 GSV, 0x100000 GLL,
  0x1 GNS, 0x8 GST (ST's comments). 1 KB RX ring. `xteseo` wakes on each
  line (flag 0x00800000). About 6 KB code, 1.9 KB RAM (Cortex-M3, -Os,
  against ST's F2 HAL headers). `teseo_test`: a module with RAM and flash
  message lists, reboots, value formats, refusals, lost replies.
- Time-of-flight rangefinders (the owner's plan, 2026-11-06: an Ethernet
  photoeye for conveyors, adjusted and taught over the network, perhaps a
  camera for jams; the bench part is a VL53L0X). `Rangefinder`
  (`isensor/inc`, m, NAN without a valid target). Both drivers: GPIO1 on
  `onInt()` (`use_interrupt`: a backstop poll a period and a half on) or
  data-ready polled from three quarters of a period, no result in two
  periods + 200 ms fails and starts again from a soft reset, `reconfigure()`,
  `late()`. Not run on a chip; compiled for Cortex-M4F against ST's L4 HAL
  headers on `Stm32HalI2CTransport` (about 4.2 KB code each, 376/700 bytes of
  RAM over the transport).
- `vl53l1x<TTransport>` (VL53L1X 0xEACC and VL53L4CD 0xEBAA, I2C 0x29):
  16-bit registers by `writeBytes()` (index, data) and `readBytes()` (a STOP
  between, as Pololu's VL53L1X library; ST's ports use a repeated start).
  Soft reset (0x0000 0 then 1, from ST's full API via Pololu: the ULDs don't),
  boot (0x00E5 bit 0, NACKs not faults, 1 s), the model ID (`param.chip` any or
  one), ST's ULD `SensorInit()` (the 91 byte default configuration in 30 byte
  writes, a first ranging for the VHV, 0x0008 = 9, 0x000B = 0, L4CD 0x0024 =
  0x0500), then the parameters as ST's Set...() calls write them: L1X distance
  mode, the budget table (next value up), inter-measurement (PLL x ms x 1.075),
  ROI (centre from 0x013E, 199 above 10); L4CD `SetRangeTiming()` (oscillator
  0x0006, float 1.055 factor; 0x21 back to back when the period register is 0,
  even from a PLL whose low 10 bits are 0); offset, crosstalk, signal and sigma
  only when asked (the chip's NVM offset is kept otherwise). `io_2v8` sets
  0x2E/0x2F bit 0 (SparkFun's L1X copy has them set; ST's stm32duino ports
  don't). GPIO1's polarity from 0x30 bit 4 (L1X active high, L4CD low). The
  result block 0x0089..0x0099 in one read; signal from 0x0098 (L1X) or 0x008E
  (L4CD), rates in 32 bits (ST's 16 can wrap); status ST's map (L4CD passes
  24..31 through, L1X 255; no SPADs 255). The L4CD drops the first result
  after a start, as ST's `StartRanging()`. From ST's ULD ports in stm32duino
  (VL53L1X v0.0.1, VL53L4CD v1.0.0, BSD-3), not the datasheets.
  `vl53l1x_test` (84) on `test/SimVl53l1x.h`; `vl53l1x_ref_test`
  (`-DVL53L1X_REF_DIR`, `-DVL53L4CD_REF_DIR`, stm32duino's clones;
  `test/ref/` stands in for Arduino.h and Wire.h): ST's code and the driver on
  the same simulated chip, 1000 random configurations each (oscillator, PLL,
  optical centre too), every register the same at the start, 3000 readings
  each the same. 14 deliberate breaks caught. No thresholds, calibration
  routines, address change/XSHUT, one-shot or VHV update.
- `vl53l0x<TTransport>` (VL53L0X, I2C 0x29, model ID 0xC0 = 0xEE): no register
  map is published; Pololu's vl53l0x-arduino v1.3.1 (MIT, from ST's API) is
  followed, its 80 tuning writes checked equal to ST's DefaultTuningSettings,
  the soft reset (0xBF, 0xC0 polled) and the result layout and range status
  checked against ST's API (Adafruit's and stm32duino's copies). Start-up and
  set-up are scripts (`vl53l0x_op_t` tables in flash, one transfer a step:
  writes, read-modify-writes, reads, polls with 500 ms timeouts, hooks), the
  parameters' steps built at run time (`_dyn`, 48). The timing arithmetic is
  Pololu's on a copy of the six registers (`vl53l0x_timing_t`); VCSEL changes
  each followed by a phase calibration, as Pololu. Once a VL53L0X has
  answered, a restart selects page 0 first (a script cut short in the SPAD
  handshake left page 7, where 0xC0 isn't the ID: found by the test) and an ID
  of 0 is reset again; a chip that never answered 0xEE gets no writes. Result:
  12 bytes from 0x14 (ST's `GetRangingMeasurementData()`), status ST's PAL map
  without its software sigma/ref-clip/ignore checks. `vl53l0x_test` (69) on
  `test/SimVl53l0x.h` (eight register pages, reset, NVM handshake,
  calibrations, back to back and timed); `vl53l0x_ref_test`
  (`-DVL53L0X_REF_DIR`): Pololu's library and the driver on the same simulated
  chip, 1000 random chips and set-ups, every register on every page the same,
  the same budget kept and ranges. 16 deliberate breaks caught. No single
  shot, thresholds, offset/crosstalk calibration, address change/XSHUT, or
  ST's sigma estimate.
- `vl53l8cx<TTransport, N>` (ST VL53L8CX, 4x4 or 8x8 zones, N = 1..4
  targets a zone, ST's compile-time VL53L8CX_NB_TARGET_PER_ZONE; the
  photoeye's zone grid, on SPI by the owner's choice of 2026-11-06): an
  `iBlockTransport` (2-byte address, bit 15 set to write, as ST's SPI
  platform; SPI mode 3). Follows ST's ULD 1.3.0 (stm32duino's VL53L8CX 2.1.0,
  BSD-3) step for step: optional LPn cycle (`iVl53l8cxPins`), ST's reboot,
  boot polled, the 86016 byte firmware to pages 9-11 in 4096 byte transfers,
  MCU reset and boot, checksum 0x0C0B6C9E, the NVM offset data, offset and
  crosstalk (4x4 averaged from 8x8 as ST does), ST's default configuration
  (byte 107 set for N), pipe control, target count, single range; then
  set_resolution, frequency (held to 1..60 / 1..15, general knowledge of
  ST's documentation), ranging mode, integration time (autonomous),
  sharpener, target order, start_ranging (every output but the motion
  indicator; the firmware's frame size and laser flag checked). DCI
  commands (ST's dci_read/write/replace) and polls are script steps
  (`vl53l8cx_op_t`; the init in flash, the rest built at run time);
  ST's poll timeouts (2 s, 500 ms boot, 5 s stop), its 10 ms pause only
  while not answered. Frames polled from 3/4 of a period or on `onInt()`,
  parsed as ST's get_ranging_data() (block headers, ST's scaling, status 255
  with no target, header/footer IDs: a mismatch is dropped and counted); a
  GO2 error or no frame in 2 periods + 500 ms fails and restarts (LPn
  cycled). `reconfigure()`: ST's stop_ranging(), set-up, start. Results
  per zone and target (`vl53l8cx_results_t<N>`, reflectance and number of
  targets included: the photoeye's reflective-surface check needs them);
  `getRange()` the nearest valid target (status 5 or 9, ST's comment).
  ST's buffers (firmware, default configuration and crosstalk, NVM command)
  are vendored unchanged in `third_party/st` (with its licence and a
  stand-in platform header), compiled once as C (`vl53l8cx_buffers`, 87.8
  KB of flash). Each command to the firmware ends at 0x2FFF (all of ST's
  do) and goes in one transfer. `xvl53l8cx` (CMSIS-RTOS2, flag
  0x00100000). `vl53l8cx_test` (70) on `test/SimVl53l8cx.h` (pages, the
  boot and firmware checks, the command area, a DCI store with made-up
  starting values, frames built from the output list; byte by byte, over a
  bare transport and the real SpiBlockTransport); `vl53l8cx_ref_test` and
  `vl53l8cx_ref4_test` (`-DVL53L8CX_REF_DIR`): ST's C ULD and the driver on
  the same simulated chip, 200 random chips (NVM) and set-ups each, pages 0
  and 1, the command area, every DCI value and data block the same, 600
  random frames value for value, and again after a stop and reconfigure. 19
  deliberate breaks caught. Found on the way: a firmware page's last byte
  lands on 0x7FFF, so the page register must only take a transfer that
  starts there (the simulator assumed otherwise; ST's code implies it).
  Cortex-M3 (F207) on `Stm32HalSpiBlockTransport` against ST's F2 headers,
  gnu++14 -Os, N = 2: about 8.4 KB code, 5.5 KB RAM. Not run on a chip; ST's
  datasheet not read. No crosstalk calibration, thresholds or motion
  indicator (ST's plugins), power modes, address change or sync pin.
  Since 2026-12-17 (the owner's choice: one engine for both chips) the
  driver is `vl53lmz<TTransport, TChip, N>` (`inc/vl53lmz.h`,
  `src/vl53lmz.tpp`, `inc/xvl53lmz.h`), the chip's traits (`TChip`) giving
  what differs: the revision, the init script (is_alive() and init() up to
  the NVM command), ST's buffers, the one-target block headers, five DCI
  indices, the laser check, the distance clamp, the boot poll's rule, SPI
  or not. `inc/vl53l8cx.h` holds `vl53lmz_l8cx` and the aliases
  `vl53l8cx<T, N>`/`xvl53l8cx<T, N>`; the `vl53l8cx_*` type names stay. It
  now reads the ID first (0xF0, 0x0C, then page 2, as ST's is_alive();
  `wrongChip()`, `deviceId()`) and runs on an `I2cBlockTransport` too (the
  plain index, a 1 s bus timeout). The ref tests call ST's is_alive() first
  and compare every one-byte register write in order (`regWrites`); the
  simulator takes a command as the run of writes ending at 0x2FFF (ST's L7CX
  code sends 32 byte pieces).
- `vl53l7cx<TTransport, N>` (`isensor/vl53l7cx`, 2026-12-17; ST VL53L7CX, 60
  x 60 degrees, Adafruit's breakout; I2C only, 0x29, up to 1 MHz, from the
  owner's copy of the datasheet, DS13865 Rev 8): `vl53lmz` with
  `vl53lmz_l7cx`, on an `I2cBlockTransport`
  (`vl53l7cx<Stm32HalI2cBlockTransport, 1> tof(param, &hi2c1, 0x29, mutex)`).
  Follows ST's ULD "VL53L7CX_1.2.3" (stm32duino's VL53L7CX 1.0.3, BSD-3):
  revision 0x02 (the VL53L5CX's too, so one is taken for an L7CX); FW access
  by page 2 0x03 = 0x0D and page 1 0x21 bit 4; the MCU woken with 0x0C = 0
  and page 1 0x20 = 7, 6; the MCU boot needs GO2 status 1 = 0 (else ST's
  error, `lastError()`; ST's code carries on silently after 500 ms with
  neither, this fails); no checksum and no laser flag (ST's L7CX has
  neither); DCI single range 0xCD5C, output config 0xCD60, enables 0xCD68,
  list 0xCD78, pipe 0xCF78; one-target blocks at 0xCF7C..0xD47C; negative
  distances reported as 0 (as ST's L7CX code). The rest is vl53l8cx's.
  ST's buffers (firmware "MM1.4", 86016 bytes) vendored unchanged in
  `third_party/st`, compiled once as C (`vl53l7cx_buffers`, 87.8 KB).
  Start-up sends 86 KB over I2C (about 1 s at 1 MHz). `xvl53l7cx`
  (CMSIS-RTOS2, flag 0x00100000). `vl53l7cx_test` (46) on
  vl53l8cx's `SimVl53l8cx` made an L7CX (`asL7()`: the L7CX's ID, FW access,
  wake, boot and indices, and `i2cWrite()`/`i2cRead()`, indices past 0x7FFF
  refused), over the real `I2cBlockTransport`; `vl53l7cx_ref_test` and
  `vl53l7cx_ref4_test` (`-DVL53L7CX_REF_DIR`): ST's own class over its own
  I2C code (32 byte pieces; vl53l1x's Arduino.h/Wire.h stand-ins) and the
  driver on the same simulated chip, 200 random chips and set-ups each,
  every one-byte register write in order, pages 0 and 1, the command area,
  every DCI value and data block the same, 600 random frames value for
  value, and again after a stop and reconfigure. 16 deliberate breaks
  caught (with vl53l8cx's ref test). Cortex-M4F against ST's L4 headers,
  gnu++14 -Os, N = 1: about 9.5 KB code and 4.1 KB RAM with the transport,
  plus ST's 88 KB. Not run on a chip. Not done: as vl53l8cx, the I2C_RST
  pin, the VL53L5CX (the owner's choice: L7CX only for now).
- `hts221<TTransport>` (ST HTS221 humidity and temperature, I2C 0x5F; the
  B-L475E-IOT01A's, on I2C2): a `Thermometer` and `Hygrometer`. WHO_AM_I 0xBC,
  the 16 calibration bytes 0x30..0x3F, CTRL_REG1 0 then PD|BDU|ODR (1, 7,
  12.5 Hz; written whole, AV_CONF left alone), as ST's HTS221_Init() and
  Enable()s. Every read sets address bit 7 (auto-increment, ST's
  ReadRegWrap). Each period (start to start) STATUS, then 0x28..0x2B in one
  read when T_DA and H_DA are both set; else STATUS again a tenth of a period
  on (10 ms at least) and the next period counted from the result (follows
  the chip's clock); nothing new for 3 x max(period, output period) + 500 ms
  fails and restarts (`staleRestarts()`; a power cut clears CTRL_REG1). ST's
  Linear_Interpolation() in float, humidity clamped 0..100, temperature not;
  a flat calibration line is refused. From ST's hts221-pid V2.3.2 and
  stm32-hts221 (BSD-3), not the datasheet. `hts221_test` (48) on
  `test/SimHts221.h`; `hts221_ref_test` (`-DHTS221_REF_DIR=<stm32-hts221>`, ST's
  header included by full path since ours has its name): ST's driver and this
  one on the same simulated chip, 3000 random chips, readings bit for bit,
  registers 0x00..0x3F the same. 10 deliberate breaks caught. Run on the
  B-L475E-IOT01A (2026-12-06, in `l475_davis_iss`): 28.6 C / 24.8 % beside a
  Vue console's indoor 81 F / 27 %. The same dew point, so the 2.5 F is the
  board's own heat.
- `xgzp6857d<TTransport>` (CFSensor XGZP6857D gauge pressure, I2C 0x6D;
  the hydroponics bucket's dip tube): 0xA5 read once as a check; each
  period (start to start) 0x0A to 0x30, poll until Sco (bit 3) clears (40 ms
  at most), read 0x06..0x0A: Pa = signed 24 bit / K (`xgzp6857d_param_t::k`
  from the range: 512 for 8-16 kPa parts, so 0-10 kPa), C = signed 16 bit /
  256. Oversampling (0xA6) left alone. From ESPHome's and Zephyr's drivers
  (they agree); CFSensor's datasheet not read. `xxgzp6857d` sleeps with
  osDelay. Not run on a chip.
- `analog/` (`analog_probes`, header only): `analog::PhProbe` (two buffers,
  slope scaled by absolute temperature, pivoting on pH 7) and
  `analog::EcProbe` (zero and one standard, to 25 C with alpha 0.02, TDS
  factor 0.5 or 0.7) over an `iAnalogInput`; NAN when uncalibrated, stale
  (2 s), invalid or out of range. General knowledge, not a probe maker's
  datasheet. `analog_probe_test`.
- `mpl3115a2<TTransport>` (NXP MPL3115A2, I2C 0x60): one-shot measurements
  every 5 s, start to start, in barometer, altimeter or both modes (both:
  pressure, then altitude, ALT written alone in standby before OST).
  `setSeaLevelPressure()` writes BAR_IN (2 Pa steps), again after each
  reset (default 101326 Pa). The formula and the BAR_IN default are general
  knowledge, not checked against NXP's datasheet. Run on a chip (L432KC
  bring-up, 2026-10-19) in barometer and both modes: the chip's altitude
  came out 1.2 m below that formula at -81 m (BAR_IN default), steadily;
  the host test's tolerance assumes the formula exactly.
- `ds1307<TTransport>` (DS1307 real-time clock, I2C 0x68): writes the
  control register (`ds1307_sqw_t`, the SQW/OUT pin), then reads the seven
  time registers in one transfer every `period_ms` (the chip latches them
  on START). `setTime()` queues all seven in one write (24 hour, CH clear,
  so it also starts a stopped oscillator) and reads back at once;
  `setStatus()` None/Pending/Done/Failed, and a set that fails is dropped,
  not written late. `running()` is the CH bit; a stopped chip is never
  started by itself. 12 hour mode is read. Junk BCD or an impossible date
  reports no time. Weekday from the date (0 Sunday), written 1..7. Date
  helpers `ds1307_weekday/valid/to_unix/from_unix` (2000..2099, Hinnant's
  civil algorithms; the test checks them by counting days). RAM (0x08..0x3F):
  `readRam()` reads all 56 bytes, `writeRam()` up to 32 (kMaxWriteLen);
  a time set goes first, then a RAM write, then a RAM read.
  `xds1307` sleeps with osDelay (at most 100 ms). Registers and START
  latching from the DS1307 datasheet (Maxim 19-5215); not run on a chip.
- `ds3231<TTransport>` (DS3231 real-time clock, I2C 0x68, and a
  `Thermometer`): each period (start to start) one read of 0x00..0x12
  (time, alarms, control, status, aging, temperature); queued writes, one
  transfer each, in the order time, alarm 1, alarm 2, status, control,
  aging, CONV. Control built from the parameters and alarms, never RMW; a
  read finding it (or EN32kHz) changed writes it again (`reconfigs()`).
  OSF: `timeValid()` false until `setTime()` (time, then OSF cleared).
  Status writes: 0 clears a flag, 1 keeps it, so only the flags meant are
  cleared. Alarms 1/2 polled and cleared (`alarmFired()`), INT/SQW low with
  INTCN, `readNow()` from its interrupt; both disabled at start-up. SQW 1 Hz
  to 8.192 kHz (BBSQW), 32kHz on/off, aging offset then CONV unless BSY.
  `ds3231_probe_regs()` tells it from a DS1307 (with the L432KC bring-up's
  check that the pointer wraps from 0x12 to the seconds). Checked against
  Maxim's datasheet (19-5170 Rev 10, the owner's): a conversion runs while
  BSY or CONV is set (BSY rises ~2 ms after CONV), and CONV is never
  written during one; BBSQW is only the square wave on battery; what writing
  1 to OSF does isn't stated (written 1 except to clear it). Not run on a
  chip. `ds3231_test` (92 checks, 9 breaks caught). `RtcDate.h` (`isensor/inc`, namespace `rtc`): the date code both
  RTC drivers share; `ds1307_time_t` is its `rtc_time_t`.
- Sensor interfaces (`isensor/inc`, pure): `Barometer` (Pa), `Thermometer`
  (C), `Hygrometer` (%RH), `Altimeter` (m). `bme280` implements the first
  three, `bme680` all four (altitude from the pressure and
  `setSeaLevelPressure()`, 101325 Pa until set, h = 44330 (1 -
  (p/p0)^(1/5.255)); a SeaLevelBarometer's altimeter setting as p0 puts
  it ~2.5 m below that elevation, the setting's 0.3 hPa correction),
  `SHT31` Thermometer and Hygrometer, `BMP280Sensor` (old style)
  Barometer/Altimeter/Thermometer; their getters are const, NAN until the
  first reading, and don't touch `newData()`. `SeaLevelBarometer` wraps any
  `Barometer` (a reference, not owned) with an elevation and an offset
  (added to station pressure; `calibrateTo(referencePa)` sets it) and
  reports the altimeter setting: NOAA's formula as MADIS has it,
  `((P-0.3)^0.190284 + 8.4184960528e-5 H)^(1/0.190284)` in hPa and m, and its
  inverse (`baro::altimeterSettingPa`, `stationFromAltimeterPa`). Checked
  against WeeWX's uwxutils and MetPy, not NOAA's own pages (unreachable
  here). No true sea-level pressure (needs the air column's temperature).
  `sea_level_barometer_test`.
- `SHT31<TTransport>` start-up: break (answer ignored), 2 ms, soft reset,
  clear status, read status. The break is there because a chip that kept
  its power through an MCU reset is still periodic and refuses the reset
  (seen on the L432KC board).
- `SHT31<TTransport>` periodic mode: fetches at the chip's own rate
  (`fetchPeriodMs()`, 2000..100 ms), each a period from the start of the
  last good fetch; a refused read (nothing new) is retried a tenth of a
  period later and lengthens the period 1 % (6 % at most; 0.1 % back every
  32 good fetches), so a chip with a slow clock is followed. A fast one
  loses about its drift in results (1 % fast: 1 %; it can't be seen). The
  chip's clock tolerance isn't known here (no datasheet figure read).
- `bme680<TTransport>` (Bosch BME680, and the BME688 in forced mode; I2C
  0x76/0x77 or 4-wire SPI): `bme680_param_t::bus` says which, since over
  SPI the registers sit in two pages of 128 (status 0x73 bit 4 set for
  0x00-0x7F); register numbers are the I2C ones either way, a page is
  changed (read, then written, as Bosch does) only when an access needs
  the other one. Start: chip ID 0x61 (before anything is written), soft
  reset, 10 ms, ID again, variant (0 BME680, 1 BME688; else refused), 42
  calibration bytes, control registers 0x70-0x75 read once so their spare
  bits are kept; then ctrl_hum, config, ctrl_meas, res_heat_0, gas_wait_0,
  ctrl_gas_0/1 (heater set-point 0, Bosch's ODR_NONE bit). Each period
  (start to start; the first at once): ctrl_meas forced, sleep Bosch's
  measurement time + the decoded heater time, read field 0 (17 bytes)
  until new_data. Gas resistance only when gas_valid and heat_stab, else
  NAN with the flags. Heater value for `ambient_c` once (Bosch's integer
  formula moves at most a step over -40..85 C). Temperature never skipped.
  Everything from Bosch's BME68x Sensor API v4.4.8 (BSD-3), not the
  datasheet; its integer compensation kept expression for expression,
  except: shifts of negatives as multiplications, the pressure cube in 64
  bits (Bosch's overflows and reads 2048 Pa low from ~107 kPa with
  par_p10 30), the BME688 gas in 64 bits (Bosch's integer one has 100 ohm
  steps). `bme680_test` (a simulated chip, `test/SimBme680.h`, over a bare
  transport, the real I2CTransport and SPITransport) and, with
  `-DBME68X_DIR=<BME68x_SensorAPI>`, `bme680_ref_int_test`/`_float_test`:
  Bosch's API and the driver on the same simulated chip, 2000 random
  calibrations/readings/settings, bit-exact against its integer build.
  Barometer, Thermometer, Hygrometer and Altimeter (see the sensor
  interfaces below); periods start to start through `nextPeriod()`.
  ~3.8 KB code (M4F, -Os), 216 bytes RAM over the transport. No parallel
  or sequential mode (BME688 heater profiles), 3-wire SPI or self test;
  not run on a chip.
- `bmp390<TTransport>` (Bosch BMP390, and the BMP388: chip ID 0x60/0x50,
  I2C 0x76/0x77; a `Barometer` and `Thermometer`): reads the ID before
  writing anything, waits for cmd_rdy, soft resets (10 ms settle), reads
  the ID again and ERR (cmd_err fails), the 21 calibration bytes, writes
  OSR and CONFIG (IIR) whole; then forced measurements (PWR_CTRL 0x13)
  every `period_ms`, sleeping Bosch's measurement time (234 + 392 +
  2^osr_p*2000 + 313 + 2^osr_t*2000 us), polling STATUS until both drdy
  bits, six data bytes in one read. Bosch's floating point compensation
  (BMP3 Sensor API v2.0.6) in doubles, clamped -40..85 C, 30000..125000
  Pa. `bmp390_test` (`test/SimBmp390.h` over a bare transport and the real
  I2CTransport) and, with `-DBMP3_DIR=<BMP3_SensorAPI>`, `bmp390_ref_test`:
  Bosch's API and the driver on the same simulated chip, 2000 random
  calibrations, readings and settings: temperature identical, pressure
  within 0.00014 Pa (Bosch's pow_bmp3 rounds through float), the same
  registers written. Bosch's API gives no pressure when the temperature
  was clamped; the driver does. No normal mode, FIFO, interrupts or SPI
  (SPI reads need a dummy byte dropped); not run on a chip.
- `bno085/xBNO085` (moved from safeTransport, 2026-10-13): the BNO085
  IMU's UART side, a scaffold on native FreeRTOS like `xdavis_rfm69`. Bytes
  from the `iTransport` sink go into a stream buffer (from the interrupt);
  a framer task (`startFrameAssemblerTask()`, loop body
  `processAvailableBytes()`) cuts them into frames on 0x7E with 0x7D
  escapes (XOR 0x20) and queues each `ShtpFrame` (300 bytes at most;
  longer ones dropped, not cut; a full queue drops) for `dequeueFrame()`.
  No SHTP header, channel or report parsing, no checks, nothing sent yet;
  the framing is general knowledge of BNO08x UART-SHTP, not checked
  against CEVA's document. Not a `SensorStateMachine` driver. Library
  `bno085_sensor` only with `FREERTOS_INCLUDE_DIRS`; `xbno085_test` (23
  checks) runs it on a single threaded FreeRTOS stand-in
  (`bno085/test/stub/`). Compiled for Cortex-M4F against FreeRTOS 10.3.1's
  headers; not in the STM32 static libraries; not run on a chip.

### iDisplay
- `display_core` (`inc/`, `src/`): `iTextSurface` (character cells and
  a cursor), `MonoCanvas` (1 bit frame buffer in SSD1306 page layout,
  also an `iTextSurface` of 6x8 cells), `Font5x7`, and
  `iDisplayDevice` (`text()`, `requestFlush()`, `main()`, `idle()`,
  `failed()`), which every display driver provides.
- `ssd1306/`: `ssd1306<TTransport, H>` (I2C; the control byte is the
  "register" of `writeRegs`), `ssd1306_spi` (D/C pin callback,
  `writeBytes`), `xssd1306*` (osDelay sleeps). Written like a sensor
  driver on `SensorStateMachine`. It sends only pages whose hash changed.
- `hd44780/`: `hd44780<TTransport, COLS, ROWS>` behind a PCF8574 (`writeBytes`) or
  MCP23008 (IOCON.SEQOP, then `writeRegs(GPIO, ...)`) backpack, 4-bit
  mode, three expander bytes per nibble. Diffs a shadow character
  buffer. Shows the text field's cell with the blinking cursor
  (`iTextSurface::showEditCursor`). Waits are rounded up a tick
  (1 ms ticks can be short by up to 1 ms). `xhd44780` sleeps with osDelay.
- `gui/` (no RTOS): `xScreen`/`xNavigator`, `xGuiCore` (screen stack,
  home at the bottom), `xMenu`/`xMenuScreen`, `xYesNoField`,
  `xChoiceField`, `xTextField` (`setMask('*')` for passwords: only the
  character being edited shows), `xTimeHHMM`/`xTimeHHMMSS` (a time of
  day at a fixed place; `update(s)` writes it there, from `render()`;
  dashes until set), `xButton` (ISR-safe debounce; plain,
  long press or auto-repeat via `xButtonConfig`). `xGuiCore::setIdleHome(n)`:
  home after n Refresh events in a row with no other event (0 off).
- `hw/freertos/`: `xGui` (the GUI task), `xGuiButton`, and
  `xGuiButtonGroup` (periodic osTimer that posts `Held`/`Repeat`; a pin
  interrupt cannot start a CMSIS-RTOS2 timer), CMSIS-RTOS2 only. The owner's design rule: buttons only post to the GUI's event
  queue, which holds one event (that is the flow control: presses
  arriving while it is full are dropped), and the GUI task only acts on
  events from that queue (no timer, no polling; data threads post
  `Refresh`). Screens specific to an application stay in the
  application (e.g. FeatherM0_Davis_ISS_Ethernet's weather screens).
  `xGuiTicker`: a periodic osTimer that only posts `Refresh`.
- `hmi/` (`idisplay_hmi`): an HMI described in JSON. `tools/hmi_gen.py`
  (Python, stdlib only) checks it strictly (fits, no overlaps, keys lead
  somewhere, LCD characters, at most 64 tags, unknown keys are errors)
  and writes const `xHmiLayout` tables (flash) and `<name>_preview.html`
  (the JSON embedded, drawn with the real Font5x7, sample or live values
  from PLCTransport's `GET /api/tags?names=`). `xHmi` (an `xScreen`)
  draws the current screen from an `iTagSource` (`find(name)`,
  `read(handle)`; PLCTransport's `PlcTagSource` for the tag database) and
  moves between screens on key presses. Items: text, value (width,
  decimals, unit, align; `--` unknown, `#` too long, half away from zero,
  no `-0`), state (on/off text), choice (label by value), time (seconds
  -> HH:MM[:SS]). Editable fields: a value, state or choice with
  `"edit"` (label; value: min, max, step; optional level operator or
  engineer). On a screen with fields Enter picks (inverse on an OLED,
  the LCD's blinking cursor, the label on the last row, which is the
  status line), Enter edits (PIN first for a level unless unlocked: 4
  digits, 3 tries then 60 s lockout; PINs from `setPin()`, never the
  JSON; `samplePins` only for preview/tests), Up/Down step (x10 after
  ten auto-repeats), clamped to min..max, Enter asks `Write X?` (full
  screen, `>No` picked; marker for the LCD), Yes writes through
  `iTagSource::write()` (the value as shown, rounded to its decimals),
  `Written`/`Refused`/`No value`/`Locked`/`Wrong PIN` messages on the
  last row; `setAudit()` gets every write. Edit timeout and unlock
  timeout counted in refreshes (the ticker); Home locks but keeps a
  lockout. The generator refuses Enter in such a screen's keys, fields
  on the last row, one-row displays, values with min/max/step that
  don't fit their decimals or width or aren't whole steps, more than 16
  fields. `hmi_render.js` is the same HMI in JS (drawing, keys,
  editing, PINs, timeouts), inlined into the page, where edits change
  the samples only (Live never writes); `hmi_render_test` compares it
  with `hmi_test --dump` (2400 screens and 600 key scripts, inverse,
  cursor and values written). `idisplay_add_hmi()` runs the
  generator from CMake; CubeIDE users run it by hand.
  Direction (the owner's, 2026-10-24): HMI screens are designed in JSON
  and turned into iDisplay's own primitives. Today that happens at compile
  time (hmi_gen.py -> const tables); eventually it should also happen on
  the fly (JSON loaded at run time, e.g. from storage or the web server).
  Keep new screen features expressible in the JSON and the tables plain
  data, so a run-time loader can fill the same `xHmiLayout`.
  `xHmi` also gives other ways in its rules: `checkPin()`, `pinSet()`,
  `itemText()` (a value as the panel shows it), `fieldAccepts()` (min..max,
  whole steps from min, no more decimals than shown; state 0/1 as a bool;
  a choice's value), `layout()`, `source()`, `audit()`.
- `hmi/` also: `xTagTable` (an `iTagSource` over the application's
  variables, int8..uint32, float, double, bool, and read-only getters for
  isensor's interfaces; writes exact or refused as PlcTagSource does;
  optional lock functions) and `xLabel`/`xCell`/`xCellScreen` (C++ layout,
  no JSON: a label is caption, value, unit on a row, from a variable, a
  getter or a tag; a cell a block of them with an optional inverse title,
  scrolled by Up/Down). `xFormat.h` (`formatNumber`, defined in xHmi.cpp) is
  the number formatting xHmi, labels and the shell share.
- `hmi/` also: `xTagJson.h` (`idisplay::writeTagsJson(source, names, out,
  cap)`): the preview page's Live answer, `{"tags":[{"name","value"} or
  {"name","error"}]}`, from any `iTagSource`, so a device without
  PLCTransport (an ESP32 with an `xTagTable`) serves the page itself; 6
  significant digits, `null` for NaN or a failed read, no printf or
  allocation. The page opens in Live mode at `...#live` (a device's `/`
  redirects there). `tag_json_test`, `tag_json_page_test.cjs` (node, the
  page's own `hmi_render.js`); `hmi_preview_ui_test.cjs` (Chromium) checks
  `#live` (Live polls one request at a time, each given up after max(4 s,
3 x refreshMs)). First user: hydroponics-projects' `dwc-bucket-8in/firmware`.
- `terminal/` (`idisplay_terminal`, needs itransport's `iTransport`):
  `xTerminal<COLS, ROWS, LOG_ROWS, LOG_COLS>` (a VT100 terminal as an
  `iDisplayDevice`: shadow buffers, only changed cells sent with cursor
  moves, `ESC[7m` inverse, degree as UTF-8, a frame, a log pane; two 128
  byte TX buffers in turn; `sleep` hook while refused, failed after
  `stuckMs`, backoff, full repaint; `redraw()` flag), `xTerminalKeys`
  (arrows CSI/SS3, CR/LF/CRLF Enter, BS/DEL/Esc Esc Back, Ctrl-L redraw;
  a lone Esc waits for the next byte), `xLogLines<LINES, WIDTH>` (fed by
  `dbg::setTap`, partial lines joined, optional lock), `xLogScreen`, and
  `xShell` (help, tags, get, set, pin, lock, log: set only on editable
  fields with xHmi's rules, PINs and audit, its own unlock/lockout; an RX
  ring from the ISR of `XSHELL_RX_BYTES` (64; it changes the class's layout,
  so set it the same in the library and the application), 512 byte output
  ring, listings a line at a time as room frees; 2576 bytes on an M4 with
  the logins, Wi-Fi and programs).
  Logins (`setAuth(xShellAuth)`, `terminal/src/xShellAuth.cpp`, iAuth via
  `IAUTH_DIR`): nothing runs before a login; roles replace PINs (viewer
  reads; operator sets no-level and operator fields; admin also engineer
  fields and `user list/add/del/passwd`; all `whoami`, `passwd`, `logout`;
  `pin`/`lock` refused). `loaded` (the owner's `loadUsers()` result, default
  Failed) Missing with an empty table asks for the first admin (name,
  password twice); anything else without users refuses all logins.
  Passwords echoed as stars, wiped from the line, the RX ring slot and
  `pw_` once used. PBKDF2 `stepIterations` (250) a poll, the RX ring not
  read meanwhile. iAuth's `Lockout`; `idleLogoutMs` (10 min) also ends a
  half-done dialogue; the table's generation checked at each command
  (removed: logged out; role changes taken). Changes saved at once, the
  table loaded back from the store if it refuses. Optional table lock
  (`lock`/`unlock`), never held across a poll. `shell_auth_test` (190).
  Programs (`setPrograms(iPrograms*)`, `terminal/inc/iPrograms.h`,
  `terminal/src/xShellProg.cpp`, with logins only; iMicroPython's
  `ProgramConsole` implements it): `prog`/`prog list`/`prog status` any
  role, `prog run <name>`/`prog stop` operator, `prog put <name> <bytes>
  <crc32>`/`prog rm` admin; names 1..24 of `[A-Za-z0-9_-]`; commands take up
  to five words. An upload: base64 lines, not echoed, no prompt, each
  answered `ok <bytes so far>`; a `.` line ends it, saved only if the length
  and zlib CRC-32 match (else "not saved: ..."); a bad line answers "upload
  failed" once and the rest is swallowed until `.`; Ctrl-C, 30 s without a
  line (`kUploadIdleMs`) or the idle logout cancel it. A 64 character line
  and its CR (65 bytes) at 115200 arrive inside one 10 ms poll and overflow
  the 64 byte ring: `terminal/tools/prog_upload.py` (pyserial; compiles a
  `.py` with mpy-cross; getpass or `--password-env`, the password never
  printed; logs in and out only if the shell wasn't logged in; `--run`,
  `--print` for pasting) sends 36 bytes (48 characters) a line and waits for
  each `ok`; pasting needs `XSHELL_RX_BYTES` 256. `prog_upload_test`
  (Python, pyserial, `-DMPY_CROSS` for the `.py` case) runs the tool against
  `shell_pty_host` (xShell on a pty, programs to a folder): 1..6000 bytes
  byte for byte, no RX bytes dropped. xShellProg 2.5 KB code (M4, -Os). `inc/xDisplayMirror.h`: one GUI
  on two displays (idle when each is idle or failed). Tests:
  `terminal_test` (a VT100 model, a UART that reads its buffer when the
  send finishes), `shell_test`, `shell_auth_test`, `cell_test`. The VT100 sequences are
  general knowledge. Run in PuTTY (Windows, 115200 over the ST-LINK's
  virtual COM port, UTF-8) on the L432KC bring-up, 2026-10-19:
  `xTerminal<40, 7, 14, 79>` with an `xCell` of five `xLabel`s under `xGui`,
  the frame, inverse title, degree sign, changed cells and the log pane
  drew right, and Ctrl-L repainted. The arrow keys had nothing to do on
  that screen, so whether PuTTY's arrows reach `xTerminalKeys` is unseen.
  A `> ` prompt on the cell's last row took typing and Backspace (the
  owner's report, 2026-10-24). Whether that line is `xShell` or the
  bring-up's own command line (its commands `o`, `a`, `t`, `h` are the
  bring-up's) wasn't checked here: the bring-up's source isn't in this
  repository.

### iRadio
- `davis/` pure logic (`davis_protocol` library): `DavisProtocol` (hop
  tables, `intervalTicks()`, `reverseBits()`, `crc16()`, `checkCrc()`,
  `decode()`), `DavisSchedule` (per-station sync, misses, discovery;
  times in the clock's ticks, 1/16 ms by default, signed differences),
  `DavisWeather`.
- `davis_rfm69<TTransport>` (header only, `davis/src/davis_rfm69.tpp`):
  a `SensorStateMachine`; register writes are queued as ops and run one
  transfer each. It sets `SPITransport::AddressBit::WriteHigh` on an
  SPITransport (the RFM69 sets bit 7 to write) and reads the sync word
  back after configuring. Good packets go to the virtual `deliver()`.
  `setClock(iClock*)` times packets by that clock (Stm32RtcClock) instead
  of nowMs; `onDio0At(ticks)` takes a hardware-latched time. Clock steps
  (the RTC set) are found by comparing the clock with nowMs and
  `DavisSchedule::shift()`ed. The schedule counts in the clock's ticks
  (`begin(..., ticksPerSecond)`); callers re-plan when `expired()`.
- `hw/freertos/xdavis.h`: `xdavis<TReceiver>`, the receiver in a task;
  `xdavis_rfm69<T>` and `xdavis_sx1276<T>` are aliases of it (their own
  headers). Native FreeRTOS (queue, stream buffer, task notifications),
  like iNetTransport's hw/freertos; CMSIS-RTOS2 has no stream buffer.
  `sleep()` is `ulTaskNotifyTake()`, woken by `onDio0FromISR()`,
  `onDio2FromISR()` (SX1276) and by commands.
- `davis_sx1276<TTransport>` (header only, `davis/src/davis_sx1276.tpp`):
  davis_rfm69's receiver on an SX1276 in FSK mode, same schedule, param
  fields, packets, stats and clock code (copied, not shared: a common base
  is possible). Startup: RegVersion 0x12; RegOpMode sleep, sleep, standby
  (LongRangeMode changes only in sleep; reset 0x09 has LowFrequencyModeOn
  set, general knowledge); the Davis registers (`rfm95/inc/SX1276FskRegs.h`,
  from LoRaMac-node's sx1276Regs-Fsk.h); image calibration at the band's
  middle channel (`davisMiddleChannel()`: the tables are in hop order),
  polled, 100 ms timeout, again after `setBand()`; RegOpMode and the sync
  word read back. RSSI and RegAfc (reported as feiHz) are read at
  SyncAddress (DIO2 mapped 11, or polled), because RegRssiValue is live and
  reads the noise after PayloadReady (as LoRaMac-node does on DIO2);
  `stats().rssi_late` counts the misses. The listen state issues the flag
  read itself and the sync case issues the signal read at once, to save a
  pass inside the 4.2 ms window. No sync word tolerance (the chip has
  none); RegRssiThresh doesn't gate RX (preamble detect starts AGC/AFC).
  After a packet that keeps the channel, RestartRxWithoutPllLock on top of
  AutoRestartRxMode. `test/sim/SimDavisSx1276.h` models these (reset
  0x09, LoRa bit, sync at 2.5 ms, noise after the packet, no second packet
  until restarted, image cal 10 ms and a 20 MHz window).
- `test/sim/SimDavis.h`: RFM69 at register level plus ISS stations with
  6.7 ms airtime and 1 ms RX settling; `test/stub/` is a single threaded
  FreeRTOS in which time passes only inside `ulTaskNotifyTake()`.
- `rfm95/` (header only): `rfm95<TTransport>`, the RFM95W / SX1276 in
  LoRa mode, on `SensorStateMachine`. One request at a time, each with
  its own `lora::Config` (frequency, SF 7-12, bandwidth, CR, preamble,
  CRC, I/Q inversion, power), as LoRaWAN uses a radio. `transmit()`,
  `receive(cfg, symbols)` (RX single, 1-1023 symbols; 0 = RX
  continuous until `standby()` or the next request), `powerDown()`,
  `takeEvent()` (tx_done, rx_done with RSSI/SNR, rx_timeout, crc_error,
  fault; two 255 byte slots, overflow counted). Events are stamped in
  `onDio0/1()` (interrupt) or at the poll, in `iClock` ticks with
  `setClock()`. Register writes are queued ops (at most 26, measured;
  32 slots), whole values, never read-modify-write; the FIFO in 32 byte
  pieces. Startup checks RegVersion 0x12 and reads back the mode and
  sync word. Timeouts: TX at time on air + 200 ms, RX single at its
  window + 100 ms, then `fault` and a restart after 1 s. PA_BOOST only
  (2-17 dBm, 20 with PaDac 0x87, OCP 100/140 mA), capped by
  `maxPowerDbm`. 500 kHz errata (0x36/0x3A). LDRO when a symbol is over
  16 ms. Sync word 0x34 (LoRaWAN public, TTN). WriteHigh address bit on
  an SPITransport. `xrfm95`: CMSIS-RTOS2 thread flag 0x04000000. About
  1.5 KB of RAM. `SX1276Regs.h`, `LoRaPhy.h` (FRF = f*2^19/32 MHz,
  Semtech's time-on-air formula, RSSI -157 + r + r/16 (+ SNR if
  negative), SNR raw/4): values from Semtech's LoRaMac-node, checked
  against arduino-LoRa, not against the datasheet. DetectOptimize and
  DetectionThreshold are left at reset (their upper bits unverified).
  `rfm95` implements `lora::iLoRaRadio` (`rfm95/inc/iLoRaRadio.h`: the
  radio as the MAC sees it, `lora::Event`; `rfm95_event_t` and
  `rfm95_ev_*` are its names for them). An RX single's safety deadline
  allows for a 255 byte packet that began inside the window.
- `crypto/` (header only, `radio_crypto`): `Aes128` (both ways),
  `AesCmac` (RFC 4493), `Sha256` and `HmacSha256`; table based, not
  hardened against side channels. Checked against FIPS-197, RFC 4493,
  FIPS 180-4, RFC 4231 (and OpenSSL/hashlib on random inputs).
- `third_party/monocypher/`: Monocypher 4.0.2 (BSD-2 / CC0), vendored
  unchanged, `monocypher` (C99) library; only its Ed25519 is used.
- `lorawan/`: the `lorawan` library: `LoRaWanFrame`
  (1.0.x frames, keys, MIC, payload crypto; pure functions, checked
  against the lora-packet npm library), `Region` (what differs per
  region) and `RegionUS915` (subBand 2 = TTN; tables and LinkADRReq rules
  from LoRaMac-node v4.7.0), and `Mac`: LoRaWAN 1.0.4 Class A, OTAA,
  written here (not LMIC/LoRaMac-node). Injected: an `iLoRaRadio`, a
  `Region`, an `iSessionStore` (91 byte record with DevEUI and CRC).
  DevNonce saved before each join request (save fails: not sent);
  JoinNonce must increase; FCntUp saved ahead in `saveEvery` steps;
  FCntDown 32-bit and increasing. RX windows from the TxDone stamp with
  LoRaMac-node's `ComputeRxWindowParameters` (`Mac::rxWindow`); join
  backoff 1%/0.1%/0.01% (RP002); confirmed retries after RX2 + 1-3 s;
  ADR backoff (64/32, LoRaMacAdrCalcNext); sticky answers for
  RXParamSetup/RXTimingSetup; LinkADRReq blocks answered once each;
  NewChannel/DlChannel/TxParamSetup skipped without an answer.
  `main()` runs the radio too (one thread); `sleepHintMs()` and
  `xLoRaWanMac` (CMSIS-RTOS2, flag 0x08000000, `wakeFromIsr()` after the
  radio's `onDio0()`) sleep exactly as long as allowed. `Mac` 1.4 KB RAM.
- `meshcore/` (`meshcore` library): a MeshCore node (protocol v1, as in
  MeshCore firmware v1.12+, MIT, meshcore-dev/MeshCore). `MeshPacket`
  (header, transport codes, path with 1-3 byte hashes, payload <= 184,
  packet hash = SHA-256 of type + payload, first 8 bytes), `MeshCrypto`
  (AES-128-ECB with zero padding + 2 byte HMAC-SHA256 tag keyed with the
  32 byte padded secret; channel hash = SHA-256(key)[0]; the "Public"
  key), `MeshIdentity` (Ed25519 via Monocypher from a 32 byte seed;
  public keys starting 00/FF refused), `MeshMessages` (adverts: key,
  time, signature over key|time|app data, app data <= 32 bytes with
  flags/location/features/UTF-8 name; group text "sender: text" <= 160
  and group data type|len|data <= 165), and `Node` over any
  `iLoRaRadio`: RX continuous, duplicate table (64 hashes), adverts
  verified, group channels (4) opened, its own packets sent by flood
  through a queue of 3 with MeshCore's 50%/hour airtime budget and
  listen-before-talk (120-480 ms waits, forced after 4 s). Sync word
  0x12 is the radio's (rfm95_param_t::syncWord); US default 910.525 MHz
  SF7 62.5 kHz CR5, preamble 32 (16 above SF8), 17 dBm. Not a repeater;
  no direct messages, ACKs, paths or regions yet. A device runs either
  LoRaWAN or MeshCore. `xMeshNode` (CMSIS-RTOS2, flag 0x10000000).
  Node 2.7 KB RAM; ~23 KB flash with Ed25519 (M4, -O2); advert verify
  needs ~2.4 KB of stack (use a 4 KB task). Checked against MeshCore's
  own Packet.cpp, Utils.cpp and Identity.cpp built on the PC (900
  vectors; a sample in meshcore_packet_test).
- `iLoRaRadio` also has `channelBusy()` (a header heard in RX continuous,
  no RxDone yet; forgotten after a 255 byte packet's time) and `busy()`
  (a request queued or transfers under way: call main() again).
- `sx126x/` (header only): `sx126x<TTransport>`, the SX1262 (SX1268,
  LLCC68 within its SFs, the STM32WL's radio) in LoRa mode, on
  `SensorStateMachine` over an `iBlockTransport` (opcode and address as
  the header, then data: one transfer a command, the packet in one
  WriteBuffer/ReadBuffer). An `iLoRaRadio` like rfm95, so the MAC and the
  MeshCore node run on it unchanged. The board's pins through
  `sx126::iPins` (BUSY, optional NRESET, optional RXEN/TXEN via
  `rfSwitch()`), injected in `sx126x_param_t::pins`; also TCXO voltage
  and start time on DIO3, DIO2 as RF switch, DC-DC or LDO, RX boosted
  gain, OCP, `maxPowerDbm` (22). BUSY is checked before every transfer
  (4 re-checks, then 1 ms sleeps, a fault after 100 ms); a sleeping chip
  holds it high and is woken by a GetStatus that doesn't wait. Startup:
  NRESET, version string at 0x0320 starts "SX126", standby, clear device
  errors, TCXO, regulator, LoRa, fallback STDBY_RC, Calibrate(0x7F), no
  device errors, DIO2, buffers at 0, the IRQ mask (DIO1: TxDone, RxDone,
  HeaderErr, Timeout), the sync word, the TX clamp, then the chip mode
  and sync word read back. Each request: standby, image calibration when
  the band changes, frequency (f * 2^25 / 32 MHz, rounded), modulation,
  packet params; TX: 500 kHz workaround, PaConfig (4, 7, 0, 1), OCP after
  it, TxParams (-9..22 dBm, 200 us ramp), WriteBuffer, SetTx(no timeout);
  RX: symbol timeout (max 248, LoRaMac-node's) and register 0x0706, IQ
  workaround, RX gain, SetRx (0xFFFFFF continuous, ~65 s timer + symbols
  single). The three datasheet workarounds read-modify-write (15.1, 15.2,
  15.4, as Semtech and RadioLib do); 15.3 is for implicit headers only.
  IRQs are cleared as soon as read (only those bits); RX continuous reads
  the packet from GetRxBufferStatus's start. A header error is a
  crc_error in RX single. Sync word given as the SX1276's byte (0x12 ->
  0x1424, 0x34 -> 0x3444), so SX1276 and SX126x radios with the same
  `syncWord` talk. powerDown() is a cold sleep; the next request wakes
  and restarts it. With a TCXO every TX/RX starts its start time late
  (STDBY_RC): give LoRaWAN `radioWakeMs` 3 + tcxoStartMs. 1.8 KB RAM;
  ~10 KB code (M0+, -O2). `xsx126x` (CMSIS-RTOS2, flag 0x20000000,
  `wakeFromIsr()`). Numbers from LoRaMac-node v4.7.0 and RadioLib, not
  the datasheet (not downloadable here). `SX126xCmds.h`; namespace
  `sx126` (the class template takes `sx126x`).
- `hw/zephyr/inc/ZephyrSx126xPins.h`: `sx126::iPins` on Zephyr GPIOs
  from the devicetree, DIO1's interrupt, an optional power pin held on.
  `examples/zephyr/rak4631_meshcore`: a MeshCore node on the RAK4631
  (`sx126x<ZephyrSpiBlockTransport>`, `xMeshNode` in an `osThreadNew()`
  thread; 60 KB flash, 21.5 KB RAM). RAK4631 settings are MeshCore's:
  TCXO 1.8 V (Zephyr's devicetree says 3.3 V), DIO2 switch, P1.05 driven
  high (Zephyr's devicetree calls it an active-low RX enable), 140 mA,
  boosted RX. Built with `ZEPHYR_TOOLCHAIN_VARIANT=gnuarmemb` and the
  xPack GCC, modules hal_nordic, cmsis_6 and cmsis (no west needed:
  `-DZEPHYR_MODULES=...`; pip's docopt wheel fails here, so docopt.py
  was copied in by hand for pykwalify).
- `examples/pico/rak11310_meshcore`: a MeshCore node on the RAK11310
  (RP2040 + SX1262), Pico SDK, no RTOS: `sx126x<PicoSpiBlockTransport>`
  on SPI1 (10/11/12), NSS 13, NRESET 14, BUSY 15, DIO1 29 (pins and
  settings from MeshCore's variants/rak11310, itself from RAK's
  SX126x-Arduino), the node in the main loop sleeping with WFE for
  `sleepHintMs()`. Adds `iRadio/` (which adds itransport with
  `SENSOR_FW_HARDWARE=RP2040`). Built with Pico SDK 2.1.1,
  `PICO_BOARD=pico` (no RAK11300 board file in the SDK), UART0 console
  (USB needs the SDK's tinyusb submodule): 202 KB code, 7 KB RAM.
  `test/sx126x_pico_test`: sx126x over the real PicoSpiBlockTransport
  over itransport's RP2040 simulation, to a simulated SX1262, with an
  SX1262 on a plain bus, an RFM95 and MeshCore on the same air.
- The radio thread loops (`xrfm95`, `xsx126x`, `xLoRaWanMac`,
  `xMeshNode`) turn ms into kernel ticks (`rfm95/inc/RadioOsTicks.h`,
  `osKernelGetTickFreq()`): Zephyr's CMSIS-RTOS2 counts in its own ticks
  (32768 a second on the nRF52), where 1 "ms" would round to no wait.
  On Zephyr, nowMs is `k_uptime_get_32()`, not `osKernelGetTickCount()`.
- A simulated Davis ISS (the owner's request, 2026-12-06: a B-L475E-IOT01A
  as an ISS for a Davis console, synthetic data first, the .bin dragged onto
  the ST-LINK drive). `davis/DavisIss` (in `davis_protocol`): the VP2's 20
  packet type sequence, "no sensor" values, wind bits, gusts (max over 10
  periods), rain rate forms, `encodeVp2()`, `IssTransmitter` (sequence and
  hops), `buildAirFrame(raw, leadBits)` (bits reversed, '1' lead, 0xAA,
  0xCB89, the packet, a trailer). Facts from DeKay's notes and VPTools'
  AnemometerTX (CC-BY-SA: facts only, no code). Temperature and humidity set
  byte 4 bit 3 ("digital sensor", tenths; weewx-meteostick's meaning, from
  memory): without it a Vantage Vue console read them as an analog sensor's
  counts (164/134/116 F for 30/50/70 F; 96/89/83 % for 20/40/60 %).
  On the board (2026-12-06) a Vue console decoded wind, rain and, with the
  bit, temperature and humidity right (30 F, 20 % shown for 30 F, 20 % sent).
  `davis_iss_test`.
  `davis/inc/DavisIssSender.h` (`IssSender<TRadio>`): the schedule on an
  iClock-like counter, each packet loaded `loadLeadMs` (20) ahead and fired
  on its time (times add the interval, not the moment sent), skipped at
  half an interval late (the station hops on); the interval is computed in
  `begin()`, from the transmitter's ID (begin the transmitter first).
- `spirit1/` (header only, `spirit1`): `spirit1<TTransport>`, the ST SPIRIT1
  as a transmitter over an `iBlockTransport` (headers 0x00 write, 0x01 read,
  0x80 command; the two status bytes are MC_STATE1/0). An op queue (36:
  write, read, command, RMW with an optional value from a member, MC_STATE
  wait; overflowing it is a fault) on `SensorStateMachine`. Startup, as
  ST's B-L475E-IOT01A SubGhz example and `spsgrf.c`: SDN (or SRES), READY,
  DEVICE_INFO (00 00 / FF FF: no chip), SpiritRadioInit()'s order, the PA,
  PktBasicInit (fixed length, no CRC/whitening/FEC), GPIO3 nIRQ, mask
  TX_DATA_SENT|TX_FIFO_ERROR. ST's VCO workaround on every frequency change
  (with a 50 MHz crystal through the reference divider and back, so
  `actualHz()` can be a 64 Hz step off); TX_DATA_SENT wins over
  TX_FIFO_ERROR (the board's chip raised both at each packet's end,
  2026-12-06; counted in `txFifoErrors`), and TX_FIFO_ERROR alone is not a
  fault: it waits for TX_DATA_SENT until the air time's timeout (twice in
  260 packets the read on nIRQ's edge caught it alone, the chip already
  READY); a fault records its state, op,
  MC_STATE0 and IRQ_STATUS0 in `stats()`; the first TX gets
  SpiritManagementWaCmdStrobeTx(). `load()` (frequency, FIFO) leaves READY
  with the packet in; `fire()` is the TX strobe; IRQ status polled every
  `pollMs` or on `onIrq()`, air time + 50 ms timeout. `Spirit1Regs.h`:
  ST's arithmetic (synth word exact in integers, data rate, deviation in
  float as ST, channel filter table, IF offsets, PA curve, WCP). Two bugs
  in ST's code not copied: SearchChannelBwME reads past its 90 entry table;
  SearchDatarateME's mantissa wraps (256 stored as 0, halving the rate; or
  254 at an exponent's bottom where 0 is exact): spirit1 takes the nearer.
  `spirit1_test` (352) on `test/sim/SimSpirit1.h` (registers with made-up
  reset values, states settling after reads, VCO calibration words, the
  FIFO, packets with frequency, rate, deviation and sync; faults);
  `spirit1_ref_test` (`-DSPIRIT1_REF_DIR=<SubGhz/Common>`, `test/ref/spirit1`
  stands in for ST's device header): ST's functions against Spirit1Regs.h on
  200000 inputs, and ST's flow and the driver on the same simulated chip in
  1000 random set-ups (5 crystals), registers 0x00-0xEF and every packet the
  same (two hops in 6000 a 64 Hz step apart: ST's double rounding in the
  divider round trip). From ST's library, not the datasheet (not read).
- `davis_iss_e2e_test` (55): IssSender -> spirit1 -> SimSpirit1 -> an air
  that demodulates the bits (16 preamble bits, then CB89; channel within
  2 kHz, 19.2 kb/s +-1 %, deviation 8-12 kHz) -> SimRfm69 -> davis_rfm69.
  Stations 1 and 6 found in about 90 s, every packet heard for 10 minutes,
  the weather right; recovery after a radio fault; 25 kHz deviation not
  heard. A run with the wrong interval (station 6 at station 1's rate) was
  also heard with nothing missed: davis_rfm69 is lenient about intervals.
- STM32_L475_Examples' `l475_davis_iss` (CMake, bare metal, `README.md`): the
  B-L475E-IOT01A as ISS transmitter ID `ISS_TX_ID` (1). SPI3 5 MHz mode 0,
  CS PB5, SDN PB15, GPIO3 PE5 (ST's spsgrf_io.h), USART1 PB6/PB7 115200 (the
  ST-LINK VCP, ST's BSP), LED2 PB14. 80 MHz MSI+PLL trimmed by the LSE; the
  RTC on the LSE at 16384 ticks/s (`Stm32RtcClock`; LSI fallback logged);
  one loop: radio, sender, log ring by UART interrupt, IWDG (4 s), WFI
  while the radio waits. Its own `L475SpiBlockTransport` (SpiBlockTransport
  with `Stm32HalSpiBlockTransport`'s HAL calls, no RTOS) and
  `Stm32SpiItCallbacks.cpp`. Built with xPack GCC 14 against ST's
  stm32l4xx_hal_driver, cmsis_device_l4 (startup and system file) and
  CMSIS: 27.8 KB flash, 9.3 KB RAM, no warnings. Since 2026-12-06 the
  temperature and humidity are the board's HTS221 (`hts221<L475I2CTransport>`:
  I2CTransport with the HAL's _IT calls, no RTOS, `Stm32I2CItCallbacks.cpp`;
  I2C2 PB10/PB11 AF4, timing 0x00702681 from an 80 MHz PCLK1, ST's BSP),
  "no sensor" until a reading and after a failure. Wind, rain, UV and solar
  are "no sensor" unless `ISS_DEBUG` (CMake, 0..3) makes them up: 1 wind,
  rain, UV, solar; 2 also fixed temperature, humidity and wind; 3 the sweep
  (since 2026-12-07; before that they were always made up, and
  `ISS_FIXED_WEATHER`/`ISS_SWEEP` were levels 2 and 3). 37 KB flash,
  no warnings. On the board (2026-12-06) the Vue showed 83 F / 25 % outside
  for 83.5 F / 24.8 % sent. A long run (the owner's logs, 2026-12-07, to
  60,840 s, about 16.9 h): 23,756 packets, none skipped, no load fails, radio
  faults or VCO lock failures, no log lines dropped, a TX FIFO flag with every
  packet (as known), 23 a minute at 2.561 s (station 1), the latest 16 RTC
  ticks (~1 ms) late; the HTS221 60,840 readings with no stale restarts
  (28.4-29.1 C, 24.8-36.0 % RH).
- `test/sim/SimAir.h`: the air and a `Radio` base any simulated chip
  derives from (frequency within BW/8, SF, BW, LDRO, two-byte sync word
  and I/Q must match). `test/sim/SimSX126x.h`: an SX1262 as an SPI slave
  byte by byte (status bytes, reads clocked out as the bytes go in),
  BUSY (high one read after each command, ms after calibration, reset
  and wake, always asleep; commands while BUSY are counted, never
  obeyed), cold sleep, NRESET, a TCXO that must be configured at the
  right voltage (else XOSC_START_ERR and no TX/RX), its start delay, DIO2
  needed for the antenna, OCP reset by SetPaConfig, made-up register
  reset values so RMW is checked, RX continuous packets placed one after
  another; transports `Sx126xBus` (bare) and `Sx126xSpi` (the real
  SpiBlockTransport), and `Sx126xPins`.
- `test/sim/SimSX1276.h`: SX1276s at register level on that `Air`
  (frequency, SF, BW, LDRO, sync word and I/Q must match; collisions;
  the LoRa bit only changes in sleep; RX single symbol timeouts; DIO0/1;
  faults: absent, stuck, refused, broken TX, corrupt CRC; a radio entering
  RX may still lock onto a preamble with 6 symbols left; ValidHeader
  raised after preamble + header; `inRange` for topologies), and a
  `sniff` hook for a gateway. `test/sim/SimLoRaWanServer.h`: a TTN gateway and
  network server for one device on sub-band 2, with its own US915 numbers
  and its own AES inverse cipher (join accepts are made by decrypting).
  `rfm95_test` (171 checks), `aes_cmac_test` (FIPS-197, RFC 4493),
  `lorawan_frame_test` (124), `lorawan_mac_test` (318),
  `meshcore_crypto_test` (41), `meshcore_packet_test` (72),
  `meshcore_node_test` (152: nodes, a test repeater, MeshCore-made
  packets, LBT, the budget, faults, `xMeshNode`), `sx126x_test` (275:
  startup variants, links, SX1276 interop both ways, IQ, timeouts,
  header/CRC errors, power, sleep, faults, the real SpiBlockTransport,
  `xsx126x` at 1 kHz and 32768 Hz ticks, a LoRaWAN join with a downlink,
  MeshCore between an SX1262 and an RFM95; 18 deliberate breaks caught),
  `sx126x_pico_test` (26, over the simulated RP2040).

### iCan
- `inc/iCan.h` (`can::`): `Frame` (id, extended, rtr, dlc, data, ticks),
  `Config` (bit rate, sample point in permille, `Mode` Normal/ListenOnly/
  Loopback, `autoRestart` + `busOffRestartMs` after bus-off, `inOrder`),
  `State` (Stopped, Fault, BusOff, ErrorPassive, ErrorWarning, ErrorActive),
  `Stats`, and `iCan` (`start`, `stop`, `send`, `receive`, `state`, error
  counts, `txPending`). Queues are single producer, single consumer:
  `send()` from one thread, `receive()` from one, `main()` in the driver's.
  No CAN FD. Implemented by `mcp2515` and `Stm32BxCan`.
- `mcp2515<TTransport>` (header only, `mcp2515/src/mcp2515.tpp`), on an
  `iBlockTransport` (instruction and address as the header): param `oscHz`
  (the module's crystal), `intPin` (`onInt()` from INT's falling edge),
  `pollMs` (1 without INT; 10 is a fair backstop with it). `start()` checks
  the timing at once (`mcp251x::computeTiming`: the smallest prescaler with
  6..25 TQ and an exact bit rate, PS2 nearest the sample point asked for,
  SJW 1; an 8 MHz crystal can't make 1 Mbit/s and is refused). Startup:
  RESET, 5 ms + a tick, CANCTRL & 0x17 == 0x07 (Linux's probe; an absent
  chip fails at once), CANSTAT in configuration mode, CNF3..1 + CANINTE
  (0xBF) in one write, CANINTF/EFLG cleared, RXB0CTRL 0x64 (every frame,
  rollover), RXB1CTRL 0x60, BFPCTRL/TXRTSCTRL 0, all read back, CANCTRL the
  mode (CLKOUT off), CANSTAT polled (100 ms). Running: read CANINTF+EFLG,
  READ RX BUFFER each full one (clears RXnIF), BIT MODIFY clears only the
  TX/ERR/MERR/WAK flags seen and RXnOVR; again until nothing is pending
  (an edge-triggered INT can't get stuck low). TX: LOAD TX BUFFER + RTS,
  TXB0 only with `inOrder` (equal-priority buffers go highest number
  first, datasheet 3.2), else all three. Every 1 s (and after ERRIF)
  CANSTAT..REC (0x0E, 16 bytes): a mode that isn't the one set is a fault
  (the chip reset). Bus-off: CANCTRL configuration + ABAT (a mode change
  otherwise waits for pending TX), queue dropped, back only by `start()` or
  `autoRestart` (the chip's own 128 x 11 bit recovery is not allowed).
  Namespace `mcp251x` for the registers (the class template takes
  `mcp2515`). `xmcp2515` (CMSIS-RTOS2, flag 0x02000000, ms turned into
  kernel ticks). ~5 KB code, 1 KB RAM an instance (M4F, -Os); `main()`'s
  frame 56 bytes.
- From Microchip's datasheet DS21801E (the owner sent it), every value also
  checked against Linux's mcp251x.c, Zephyr's can_mcp2515 and autowp's
  arduino-mcp2515. The datasheet disagrees with itself on CANCTRL's reset
  value (0x87 in register 10-1, 0xE7 in table 11-2): only the common bits
  are checked. BIT MODIFY works only on the shaded registers of table 11-1
  (CANINTF and EFLG are).
- `test/sim/SimMcp2515.h`: the chip byte by byte (all of table 12-1, the
  register rules, rollover/overflow, INT, ABAT, TEC/REC and EFLG, 128-cycle
  oscillator start-up, its own bus-off recovery) and a `CanBus`
  (arbitration, ACK, unstuffed frame times, ACK errors not counted once
  error-passive, a node at the wrong rate or injected noise destroying
  frames, raw frames from the test). `mcp2515_test` (116: timing, startup
  over McpBus and the real SpiBlockTransport, exchanges at 125k-1M between
  8 and 16 MHz chips, load, loopback, listen-only, alone, inOrder, bus-off
  and autoRestart, wrong rate, absent/stuck/power loss/bad config/stuck
  mode/refused bus, stop, queue full, DLC 15, tick wrap, `xmcp2515` at 1 kHz
  and 32768 Hz ticks; 14 deliberate breaks caught). The world steps 10 us
  a driver step: an assumption. `mcp2515_ref_test`
  (`-DMCP2515_REF_DIR=<arduino-mcp2515>`, `test/ref/` stands in for
  Arduino.h and SPI.h): arduino-mcp2515 on a simulated chip, exchanging
  frames with this driver.
- `hw/stm32/`: `Stm32BxCan` (an `iCan` on ST's HAL CAN driver, any bxCAN:
  F1/F2/F4/F7/L4), `xStm32BxCan` (CMSIS-RTOS2, flag 0x01000000),
  `BxCanTiming.h` (`bxcan::computeTiming` from PCLK1: exact rate, sample
  point nearest the one asked for, 8..25 TQ, BS2 >= 2, SJW 1), and
  `Stm32CanItCallbacks.cpp` (the HAL's weak callbacks: compile it into the
  application; `USE_HAL_CAN_REGISTER_CALLBACKS` 0). Instances found by
  handle (3 at most). `start()`: HAL_CAN_DeInit + HAL_CAN_Init (ABOM off,
  NART off, RFLM off, TXFP = `inOrder`), filter bank 0 32 bit mask 0 ->
  FIFO 0, notifications RX0 pending/overrun, TX empty, EWG/EPV/BOF + ERROR
  (no LEC: it would fire on every error frame, so `busErrors` stays 0),
  HAL_CAN_Start. The HAL busy-waits up to 10 ms for the peripheral in each
  of those, in `main()`'s thread. RX in the interrupt into a 32 frame
  queue; TX mailboxes filled by `main()`. ESR every 10 ms (TEC, REC, state)
  and the HAL state must be LISTENING (else a fault: something stopped it).
  Bus-off: abort mailboxes, HAL_CAN_Stop, off until `start()` or
  `autoRestart`. CubeMX: CAN1 on, its RX0/TX/SCE interrupts in NVIC (their
  handlers call HAL_CAN_IRQHandler). ~2.3 KB code, 0.9 KB RAM an instance
  (M4F, -Os), plus the HAL's CAN driver.
- `bxcan_test` (61, `-DSTM32L4_HAL_DIR=<stm32l4xx_hal_driver>`): ST's real
  `stm32l4xx_hal_can.c` (v1.13.6) compiled as C++ on the PC, over a
  simulated bxCAN (`test/stm32/sim/SimBxCan.h`): its registers are
  `sim::Reg` proxies (stand-in `stm32l4xx.h`), so every HAL write gets the
  hardware's rules (w1c flags, INRQ/INAK, TXRQ, ABRQ, RFOM, FIFO depth 3
  and overrun, ERRI, TXFP order, bus-off recovery). The rules are general
  knowledge of ST's reference manual, not checked against RM0351 here.
  HAL_GetTick() moves on while the HAL busy-waits, so its timeouts end.
  The stand-in uses ST's real `stm32l4xx_hal_def.h`; its 277 CAN defines
  are copied verbatim from `stm32l476xx.h` (Apache-2.0), and
  `bxcan_defs_test` (`-DSTM32L4_CMSIS_DEVICE_DIR=<cmsis_device_l4>`) checks
  them line by line. `test/sim/SimCanBus.h` holds the shared bus and the
  `CanNode` interface both simulated controllers implement. Exchanges
  with MCP2515s (8 and 16 MHz) and a second bxCAN (42 MHz PCLK1) at
  125k-1M, TXFP order, 300 frames back to back, FIFO overrun with the
  interrupts held off, queue full, silent loopback, silent, alone, bus-off
  and autoRestart, HAL timeouts (INAK never, never leaving init), the
  peripheral stopped behind its back, tick wrap, `xStm32BxCan`; 14
  deliberate breaks caught.
- The SparkFun CAN-BUS shield (v13; the owner's, with the NUCLEO-L476RG):
  MCP2515 with a 16 MHz crystal and an MCP2551, both on 5 V; CS D10, INT
  D2, SPI D11-D13, LEDs D7/D8, joystick on A1-A5 (to ground, no pull-ups),
  MCP2515 RESET on the Arduino reset. At VDD 5 V the MCP2515 wants 3.5 V
  for a high on SCK/SI/CS (datasheet table 13-1): 3.3 V logic is out of
  spec, and SO/INT come back at 5 V (FT pins needed). The second node: an
  L432KC with an Adafruit TJA1051T/3 breakout (VIO at 3.3 V).

### iWeather
- `rain/` (`weather_rain`; `rain/README.md` has the picture): Claude-WX's
  8" tipping bucket, 0.01" a tip, reed switch to GND with the pull-up. The
  plan (the owner's, 2026-10-27): an L432KC node on FreeRTOS with an external
  RTC (DS3231), SPI NOR + LittleFS, an SX1262 on MeshCore; the gateway an
  ESP32 (Arduino Nano ESP32 in the receiver panel's Nano socket) uploading to
  Weather Underground; the gateway sends the time. The Davis receiver is
  shelved (no working transmitters). Updated 2026-11-06 (the owner's): the
  node is the L432KC for its low power, send-only on a battery (the radio
  asleep between reports, so no time sync from the gateway: the DS3231 keeps
  time, a Chronodot breakout with SQW for the alarm wake), an RFM95 breakout
  (not the SX1262), a W25Q32 on a SOIC-8 board (JV now, RV when it ships) or
  a FRAM; a RAK4631 as the test gateway; the owner has a real 8" gauge on
  the bench. MeshCore's `Node` keeps RX continuous, so a send-only node
  needs a transmit-only mode there (not designed yet).
- `TipCounter`: 100 ms lockout from the last tip (bounces counted); a total
  that never goes back (seed it at start-up), last and shortest interval;
  32-bit atomics, interrupt writes. `rateNow()`: 3,600,000 / interval ms in
  0.01 in/hr, the time since the last tip once longer, 0 after 15 min
  (Davis-style, general knowledge). `TimeBase`: UTC from the ms tick,
  seqlock, signed 32-bit differences (24.8 days either side).
- The log: `rain/YYYY-MM.bin`, header 16 bytes ("RAIN", version 1, size 16,
  tip um 254, year, month, flags, month start Unix s), then u32 ms since the
  month's start per tip, never decreasing (a clock set back is clamped and
  counted). `RainLogWriter::write()` opens, appends, syncs and closes per
  batch (one file open at a time, so a reader can share the store between
  batches); never writes into a file whose header or length isn't right
  (badFile); a failed sync can duplicate a batch on retry, never lose it.
  `rain/total` (12 bytes, "RTOT", total, ~total). `iRainStore` (open one
  file, read, append, sync; save/load small files whole);
  `LittleFsRainStore` on `LittleFsNor` (two file buffers, the fs lock per
  call), built with `LITTLEFS_DIR` from iNetTransport's sources (`INET_DIR`).
- `LogBatcher<N>`: write at 32 tips or the oldest 60 s old; 5 s hold-off
  after a failure or with no time; full: refused and counted.
  `xRainLogger<N>` (native FreeRTOS, header only): `edgeFromISR()` stamps the
  tick (configTICK_RATE_HZ 1000) into a stream buffer (N stamps, trigger
  32, a stamp only if 4 bytes free: whole or not at all); `step()` waits at
  most what the batch allows (at least a tick unless due: never spins),
  writes, saves the total. The stream buffer's receive uses the task's
  notification index 0 (FreeRTOS V10.5.1's stream_buffer.c, read): don't
  notify the logger task otherwise.
- Messages (MeshCore group data, dev types): report 0xFF52, 20 bytes LE
  (version, flags time-valid/log-failing/log-lost/RTC-lost, seq, total,
  Unix time, rate, peak, battery mV, bounces); time sync 0xFF54, 10 bytes
  (version, flags, UTC ms). `timeSyncSteps()`: step only past 2 s (LBT can
  hold a packet 4 s). `ReportScheduler`: at start, at once on a storm's
  first tip, 60 s while raining (15 min after the last tip), 15 min dry.
- `RainAccumulator` (gateway): each report's new tips into the minute it was
  heard (60 one-minute bins: the last hour, to a report interval) and today
  since local midnight (fixed offset or an offset function for DST); after
  a silence over 30 min the hour is invalid for an hour, and the day is
  invalid if the silence crossed midnight; a total going back or jumping
  over 5000 tips is a reset (nothing counted). WU's fields (rainin "rain
  over the past hour", dailyrainin "since the start of the day", inches;
  GET rtupdate.wunderground.com/weatherstation/updateweatherstation.php,
  ID, PASSWORD = the device key, action=updateraw, dateutc "YYYY-MM-DD
  HH:MM:SS" or "now", reply "success") as openHAB's binding (citing WU's
  PWS Upload Protocol page) and pywws give them; WU's page is unreachable
  from here.
- Tests: `rain_core_test` (102), `rain_log_test` (103), `rain_log_lfs_test`
  (178; `LITTLEFS_DIR`; W25Q16 simulated, power cut at every flash op of an
  append), `rain_accumulator_test` (46), `xrain_logger_test` (39; its own
  FreeRTOS stand-in in `rain/test/stub`, receive blocking only on an empty
  buffer, woken at the trigger level, as V10.5.1). Timeouts of 60 s each.
  17 deliberate breaks caught. Cortex-M4F `-std=gnu++14 -fno-exceptions
  -fno-rtti -Os` against FreeRTOS V10.5.1: no warnings, no libatomic calls.

- `wind/` (`weather_wind`, header only; `wind/README.md`): Claude-WX's wind
  vane, the plan the owner's (2026-11-03): an RS485 board in the vane (AS5600 +
  STM32G031, Modbus RTU, `WindVaneRegisters.h` shared with its firmware, not
  written yet) read by `Rs485WindVane` on itransport's `ModbusRtuMaster`.
  `iWindVane`/`iAnemometer` (`main(nowMs)`, `direction()`/`speed()` a
  `wind::Reading` with status and time, `directionDeg()`/`speedMps()` NAN
  unless Ok); `WindVaneBase` (north offset, reversed: the vane's AS5600 faces
  down at the magnet, so probably reversed; general knowledge); faults:
  SensorFault (no magnet, no AS5600), Stale (sample counter frozen 8 polls),
  Timeout/CommError after 3 failed polls (fewer: the reading ages), the last
  good value kept. `AdcWindVane` on an `iAnalogInput` (mV band, tolerance,
  OutOfRange, Stale). `WindVectorAverager<N>` (integer sums, cm/s and Q15,
  12 bytes a slot) and `VectorMeanWindVane<N>`, a decorator: the
  speed-weighted vector mean, Calm under 0.5 m/s, InsufficientData under
  75 % of the window, Yamartino sigma-theta (general knowledge), steadiness,
  u/v. Polls and samples start to start. No anemometer driver yet.
  `wind_test` (62 checks, 12 deliberate breaks caught; with
  `modbus_rtu_master_test` 15). M4F/M0+ gnu++14 -Os: 3.6 KB code, 9.6 KB RAM
  for the master, a vane and 2 and 10 minute means. From a claude.ai session
  (`isensor_wind`) moved here; Claude-WX keeps the mechanics.

### iMicroPython
The owner's choices (2026-12-12): MicroPython's embed port (not
CircuitPython, which owns the board's main loop and USB); programs
precompiled on the PC (`mpy-cross` 1.24.1, `pip install
mpy-cross==1.24.1.post3`) and fed to a FreeRTOS thread; no scan cycle yet (a
pass over its budget is logged, not stopped); programs uploaded at the
console; the first board an Adafruit Feather STM32F405 Express with the
ATWINC1500. `README.md` is the user's side.
- `third_party/micropython_embed`: generated by `tools/gen_embed.sh` from
  MicroPython v1.24.1 (MIT) with `port/mpconfigport.h` and `modules/plc`
  (their qstrs and registration go into `genhdr/`); regenerate and commit
  after changing either. Its `port/*.c` aren't compiled: `src/upy_port.c`
  prints through the host and makes `nlr_jump_fail` the host's fatal hook
  (theirs spin for ever).
- Configuration: core features, no compiler (`.mpy` only), no file imports
  (`MICROPY_ENABLE_EXTERNAL_IMPORT` 0: built-in modules only), doubles (a tag
  arrives as a double: floats would round a DINT past 2^24 or a 0.1
  setpoint), 64-bit long ints, `MICROPY_ENABLE_VM_ABORT`, the stack check,
  the emergency exception buffer, normal error messages with line numbers.
  Built in: array, collections, gc, math, micropython, struct, sys, plc, re,
  barcode.
- `modules/plc/modplc.c` (C: MicroPython raises by longjmp, which must never
  cross a C++ frame; the host's calls in `upy_host.h` return status):
  `plc.Tag(name)` (ValueError at once if missing), `get()` (Bool -> bool;
  Number -> int when whole within 2^53, else float; can't read -> None),
  `set(v)` (bool/int/float; False when refused; an int past 2^53
  OverflowError, other types TypeError), `name()`, `plc.read`/`plc.write`
  by name, `plc.cycle()`, `plc.sleep_ms()`, `plc.ticks_ms()` (30 bits) and
  `plc.ticks_diff()`.
- `upy::Runner` (`inc/MpRunner.h`, `src/MpRunner.cpp`): `run()` in the
  program's thread (heap, stack top, stack limit given; one VM at a time,
  else Busy); `requestStop()` from any thread: `mp_sched_vm_abort()` (a jump
  to the top level past every try/except) plus the wake hook for a sleep;
  re-armed at each plc call. Results Done (also SystemExit), Stopped, Error,
  NoMemory, BadProgram. A pass is the wall time between `cycle()`s less the
  time in `sleep_ms()` (preemption counts); over `cycleBudgetMs` it is
  counted and logged, a line a second at most, the rest summed. Every write
  goes to `onWrite` (audit), every pass to `onCycle` (the check-in). Stats:
  passes, overruns, last/longest pass, reads/writes/refused, heap total,
  used, peak (sampled every 32 passes). `lastError()`: the traceback's tail.
- Found on the way: MicroPython's memory reader answers 0xFFFF past the end
  and `read_uint()` loops for ever on it, so a cut-short `.mpy` hung the
  loader; `upy_port.c` loads through its own reader, which raises. A
  traceback printed outside a handler turned an exception while printing
  into `nlr_jump_fail`: it has its own handler now. `vm_abort` was cleared
  after the program was marked running (a stop in between was lost): the
  runner clears it before. On a 64-bit PC a small int has 62 bits, so the
  2^53 check is on every int.
- `upy_test` (97 checks; ASan/UBSan and TSan clean; 9 deliberate breaks
  caught): `test/programs/*.py`, compiled into `test/programs_mpy.h` by
  `tools/mpy_to_header.py` (mpy-cross 1.24.1 built from MicroPython's
  `mpy-cross/`). Under ASan the test turns off `detect_stack_use_after_return`
  (the VM's stack check measures from a local's address) and passes
  `__builtin_frame_address(0)` as the stack top; TSan is told about
  MicroPython's own plain-bool `vm_abort` (written from interrupts by design).
- Cortex-M4F, -Os, `--gc-sections`, a minimal link that runs one program:
  117 KB of flash (newlib's math and software doubles included), 17.5 KB of
  RAM with a 16 KB heap; `mp_execute_bytecode`'s frame 136 bytes.
- Programs load from a stream (`upy_vm_source_t`, `Runner::Source`):
  v1.24.1's loader copies bytecode and qstrs into the GC heap
  (persistentcode.c), so the file is read only while loading. A read error
  is an OSError, a file cut short a ValueError. Stats (reads, writes,
  refused, heap) are per run; `heapTotal` is 0 while one runs.
- `iProgramStore` (`inc/`): one reader, one writer; the file being read can't
  be committed over or removed (Busy). `storage/LittleFsProgramStore`
  (`imicropython_lfs`, with `LITTLEFS_DIR`; LittleFsNor from `INET_DIR`):
  `<dir>/<name>.mpy` (dir `/prog`, 64 KB at most), an upload to `.part`
  then `lfs_rename` (a power cut keeps the old one; a stray `.part` goes at
  the next upload). 1.6 KB code, 812 bytes RAM (M4).
- `hw/freertos/xMpThread` (`imicropython_rtos`, CMSIS-RTOS2): an
  `iProgramRunner` (`start`, `stop`, `status`), states Idle, Starting,
  Running, Stopping. start()/stop() only ask (thread flags 1 start, 2 wake);
  a stop is never lost (`stopReq_` then `requestStop()`; the source's read
  checks `stopReq_` once the runner is running: seq_cst both sides); the
  file closed as its last byte is read, so a new version can be uploaded
  while it runs. `onCycle` every `idleCheckMs` (1000) while idle, for a
  watchdog. Sleeps in ticks rounded up (32768 Hz tested). Stack 8 KB,
  MicroPython's limit 1 KB under it. Status in relaxed atomics (TSan clean).
  2.1 KB code, 784 bytes RAM plus stack and heap (M4).
- `ProgramConsole` (`imicropython`): `idisplay::iPrograms` over a store and
  a runner (the console's lines for `prog status`).
- Tests: `upy_thread_test` (65; `test/stub/cmsis_os2.h`, std::thread; 300
  stops at random moments, store faults and delays, 32768 Hz ticks) and
  `upy_lfs_test` (42; LittleFS on `SimQspiChip`, a power cut at each of an
  upload's flash operations: 22, all left the old version; a program run
  from the store). ASan/UBSan and TSan clean (upy_test's 300/400 ms timing
  check failed once under TSan, then passed). 12 deliberate breaks across
  the shell, the tool, the thread, the store and the console, all caught.
- Not yet: the Feather F405 firmware; nothing run on a chip or under a real
  RTOS.
- Regular expressions (the owner's, 2026-12-19: a customer's script picks
  barcodes by pattern; `{m,n}` by our own expander, a step budget patched
  into re1.5): MicroPython's `re` (re1.5; match, search, sub, split, groups,
  spans). `tools/gen_embed.sh` copies `extmod/modre.c` and `lib/re1.5`
  (its `SRC_QSTR` line must come before embed.mk's include) and applies
  `patches/`: `modre-imicropython.patch` (`re1_5_stack_chk()` also calls
  `upy_re_step()`, each match starts with `upy_re_begin()`, `compile()` runs
  `upy_re_prepare()`) and `re1.5-wide-jumps.patch` (16-bit jumps: the 8-bit
  ones reach 127 bytes, which refused `[0-9A-Za-z]{1,20}`; the REL macro
  needed its parentheses: found by a C harness, a bad opcode in `|`).
  `src/upy_re_expand.c` (pure C): `{m}`, `{m,}`, `{m,n}`, `{,n}` and lazy
  forms spelt out (X{m,n} as X^m then nested `(?:X(?:X)?)?`), each count at
  most 1000, 1024 characters spelt out, parsed as re1.5 parses (classes,
  `(?:`); a capturing group takes only `{1}` (CPython keeps the last copy's
  match, which a spelt-out copy can't), a group left empty drops its
  quantifier, a `{` not a quantifier stays literal; refusals are
  `ValueError("error in regex: <why>")`. The budget (`Config::regexMaxSteps`,
  100000) counts recursions; past it `RuntimeError("regex step budget
  exceeded")`, catchable. re1.5 has no `\n`/`\t`/`\b` escapes or lookarounds,
  and a loop whose body can match nothing (`(a*)*`) recurses without end:
  the budget stops it. `re_check` (`test/re_check.py`, `re_check_host`):
  20000 random patterns and subjects through the VM against CPython's spans
  for every group; seeds 1..10: no difference beyond the documented
  refusals (~12 %) and budget stops (~0.7 %, all empty loops).
- `modules/barcode/modbarcode.c`: `barcode.next([ms])` (a `Code`: text,
  format, seq, trigger, t_ms, utc_ms, truncated; None on timeout; no
  argument waits for ever, a stop still ends it), `barcode.accept(code[,
  label])` (32 characters, no control characters). The host's side is
  `upy::iCodeSource` (`inc/iCodeSource.h`, `Config::codes`); without one
  every call raises RuntimeError. Waiting counts as sleep, not the pass.
  Stats codesIn/Accepted/Refused. Cortex-M4F -Os, no warnings: modre 3.3 KB,
  expander 1.6 KB, budget 0.2 KB, barcode 0.7 KB, MpRunner 2.2 KB.
  `upy_test` now 122. Deliberate breaks: the budget out (tests hung to the
  timeout), `{m,n}` one copy short (upy_test and re_check failed).

### iVision
The owner's choices (2026-12-17): a Raspberry Pi vision node, barcodes first
(1D and QR), phase 0; each read uploaded to AWS IoT Core, the PLC takes it
from there; no Modbus. The Hailo-10H comes later (phase 2: finding codes in
a wide view). Advisory only: never part of a safety function. `README.md`
has the messages, the AWS steps and the findings.
- `vision_core` (C++14, Linux): `FrameSlot` (the camera -> decoder
  hand-over, one frame deep, newest wins: the owner's depth-one queue),
  `BarcodeFilter` (continuous mode: a code is new again after `goneMs` out
  of view; FNV-1a 64 of format and text, 16 slots), `BarcodeNode` (polled:
  `onFrame()`, `main()`, `trigger()`; continuous, or triggered with a
  `windowMs` window, frames exposed before the trigger skipped,
  `codesPerTrigger`, NoRead at the end, an overlapping trigger closes the
  old window first: one event a trigger), `BarcodeJson` (`v`, `node`,
  `boot` random each start, `seq`; the receiver drops repeats by node, boot,
  seq; control characters escaped, invalid UTF-8 as U+FFFD plus `hex`,
  512 bytes then `truncated`), `MqttBarcodeSink` (an outbox of
  `outboxEvents`, allocated once: full drops the newest, counted `lost`; an
  event leaves only once the publisher takes it; status one slot, newest
  wins, QoS 0), `PnmImage`/`PnmFileCamera` (still images).
- `vision_script` (2026-12-19, the owner's: a customer's regular
  expressions pick the codes; iMicroPython from `IMICROPYTHON_DIR`):
  `ScriptFilter` between `BarcodeNode` and the sink, an `upy::iCodeSource`.
  Reads queue for the program (`queueEvents` 16, full drops the newest);
  `accept()` forwards from a ring of held reads (`heldEvents` 8; older ones
  refused), with the label, renumbered from 1 (no gaps); NoReads pass by;
  closed while no program runs: reads dropped and counted, never sent
  unfiltered (Second Law over convenience: a failed script is loud, not
  open). `barcode_node --script x.mpy` (`--script-heap` KB, `--regex-steps`,
  `--script-queue`): the Runner on its own thread, `print()` logged as
  `script: ...`, the status's `script`, `script_accepted`, `script_dropped`;
  events carry `"label"`. `kMaxEventJson` 4864, `kMaxStatusJson` 640. In
  triggered mode a trigger whose reads are all passed over sends nothing.
  Tests: `vision_script_test` (47; a deliberate break forwarding while closed
  caught), `barcode_node_script_test` (11), a `--script` run in
  `barcode_node_mqtt_test` (35).
- `vision_zxing`: `ZXingDecoder` on ZXing-C++ v2.3.0 (`ZXING_DIR`, readers
  only). Text is the HRI form. GS1 DataBar is not in `kLinearFormats`: it
  read 112-118 codes out of 50 empty frames with tryHarder (1 without); no
  other format gave a false read. ITF must be `itfLength` (14) digits with
  a right GS1 check digit: a code turned 15 degrees read as "0001234567".
- `vision_libcamera`: `LibcameraCamera` (`hw/linux`, C++20: libcamera's
  headers need it from 0.6), the Y plane of YUV420/NV12 and kin, dmabufs
  mapped once, `DMA_BUF_IOCTL_SYNC` round each read, `FrameDurationLimits`,
  fixed exposure and gain (`ExposureTimeMode`/`AnalogueGainMode` from
  libcamera 0.5, `AeEnable` before). SensorTimestamp's clock differs by
  pipeline (documented BOOTTIME; the virtual one steady_clock): stamps more
  than 2 s from CLOCK_MONOTONIC are replaced and counted. Built against
  Raspberry Pi's fork v0.8.0+rpt20261104 (virtual pipeline only) and
  Ubuntu's 0.2.0.
- `apps/barcode_node`: the program. iNetTransport's `xMqttClient`,
  `MbedTlsClient`, `SocketNetDevice` on itransport's `linux_rtos`, compiled
  into `vision_net`; `vision_mbedtls_user_config.h` (MBEDTLS_USER_CONFIG_FILE)
  adds `MBEDTLS_HAVE_TIME_DATE`, so the Pi checks certificate dates (the MCU
  build can't). Topics `dt/<thing>/barcode` (QoS 1, kept by xMqttClient
  without waiting) and `dt/<thing>/status`; the will "offline" (QoS 1); on
  stopping, the outbox drained (10 s at most) and "offline" sent at QoS 1
  and waited for. The thing name is the client id, 1..64 of
  `[A-Za-z0-9:_-]`. Certificates and key from files (a key readable by
  others is warned about). DNS from `--dns` or /etc/resolv.conf. Exit 0
  stopped, 1 failed to start, 2 bad command line.
- `ImageScale` (`placeScaled()`: exact integer area resampling, centred in a
  frame) and `DecodeBench` (in vision_core): the images in `test/images`
  scaled 150..50 % into a square frame, then grey and four LCG noise
  frames (seeds 1..4). Each case has a line and the totals are printed.
  `decode_bench_host` is the PC tool (exit 1 on a wrong or false read).
  `PnmImage::parse()` reads from a buffer; `load()` is stdio, because an
  ifstream pulled about 130 KB of iostreams into the Coral build. At
  324x324: 43 cases, 30 read, 8 missed, 0 wrong or false. Codes read at
  about 2 px a module; below about 1.5 px a read depends on the grid
  phase (60 % missed where 50 % read). Code128 and Code39 don't fit at
  100 %.
- `examples/coralmicro/decode_bench` (the owner's Coral Dev Board Micro,
  2026-12-19: decode bench first, no network): the bench and then the
  live camera (Y8 324x324) on the M7, under coralmicro (commit 4eddce7),
  over the serial console. What ZXing needed there:
  - `-fexceptions -frtti` (it throws; PDF417 uses dynamic_cast),
    `NDEBUG`, PIC off;
  - a force-included `std::once_flag` (the libstdc++ is single-threaded);
  - its code and constants in OCRAM, and libstdc++'s locales and streams in
    SDRAM (ITCM is 253 KB; `decode_bench_cm7_ram.ld`);
  - the FULL `libsupc++.a` by path. nano.specs swaps in libsupc++_nano,
    whose `__cxa_throw` has no .ARM.exidx, so every throw hits
    std::terminate.

  `zxing_exception_check.h` throws twice inside ZXing at start-up.
  `qemu/` runs the same code on QEMU's mps2-an500 (Cortex-M7), and
  `run_qemu_check.sh` compares it with the PC's: 113 lines agree with Arm
  GCC 9-2020-q2 (Coral's; from developer.arm.com, which redirects to
  armkeil.blob.core.windows.net) and with xPack 10.3.1-2.3. Arm 9's full
  libsupc++ has the unwind tables; its nano one, and even xPack
  9.3.1-1.1's full one, don't. GCC 10 doesn't compile Coral's own sources.
  The full library's verbose terminate handler pulled in the demangler
  (32 KB) and overflowed ITCM: the app defines
  `__gnu_cxx::__verbose_terminate_handler` itself. With Arm 9: 223 KB of
  ITCM, 315 KB of OCRAM, and an unwind index covering `__cxa_throw` and 568
  ZXing functions in OCRAM. Not run on the board.
- Tests: `vision_core_test` (154; ASan/UBSan, TSan), `zxing_decoder_test`
  (96; fixtures from `tools/make_images.py`, python-barcode and segno),
  `libcamera_virtual_test` (19; `LIBCAMERA_VIRTUAL_DATA`, libcamera's
  virtual pipeline handler), `barcode_node_mqtt_test` (30; mosquitto
  requiring client certificates, the will, a late broker, refusals with
  mbedTLS's certificate flags). A container without media devices or a
  dma-buf provider: `test/run_libcamera_virtual.sh` runs the libcamera test
  in a mount namespace with an empty media folder and preloads
  `test/udmabuf_shim.c` (a stand-in for /dev/udmabuf: the memfd itself as
  the buffer). `decode_bench_host_324` and `_fast` (the bench at 324x324; fail on a
  wrong or false read). Deliberate break: without `MBEDTLS_HAVE_TIME_DATE` the
  expired broker was accepted and the test failed.
- Decode times on this PC (one core), tryHarder on/off: 640x480 6.5/1.8 ms,
  1456x1088 22/6.4 ms, 1920x1080 29/9 ms. Reads hold from 2 px a bar, blur
  to 1.5 bars, noise to sigma 45 (ITF 10); 1D codes fail at 30-45 degrees.
- Cross-built for aarch64 (Ubuntu's g++-aarch64-linux-gnu 13, without
  libcamera): vision_core_test, zxing_decoder_test and the MQTT test passed
  under qemu-aarch64.

### iAuth
The owner's choices (2026-12-07): a terminal login with no password in the
firmware (a new device, or one after a factory reset, asks at the serial
terminal for its first admin: the cable is the proof of presence), one user
table for the terminal and the web server, the B-L475E-IOT01A first, then
Wi-Fi set up from a screen in PuTTY (typed or picked from a scan) and by
shell commands. Phases: 1 this module; 2 `xShell`'s login; 3 `WebAuth` on
the same table; 4 the L475's store on LittleFS, the Wi-Fi screen and an
ISM43362 scan.
- Platform-free, `iauth` (static), SHA-256 from iRadio's `crypto/inc`
  (`IRADIO_DIR`). `auth::Role` has WebRole's values; `auth::User` WebUser's
  fields with the name held (32 bytes), so `tools/web_user.py`'s hashes fit.
- `Pbkdf2` (one block, pads hashed once: two SHA-256 blocks an iteration;
  20000 iterations about 1.6 s on an 80 MHz M4 by estimate, not measured),
  `UserTable` (16 users; names 1..31 printable ASCII without space, quote or
  backslash; passwords 8..63 printable ASCII; the last admin can't go; blob
  "AUTH" v1, LE, 85 bytes a user, SHA-256's first 8 bytes as a check, all or
  nothing, a table without an admin refused), `makeUser()`/`UserMaker`,
  `PasswordCheck` (unknown names against a stand-in at 20000 iterations;
  `begin()` under the table's lock, `hash()` with no lock, `finish()` under
  it again: refused only if that user's salt, iterations or hash changed or
  the user went, `changed()` then; another user's change doesn't matter, and
  the role is the entry's at `finish()`), `Lockout` (3, 30 s doubling to 15 min, wraps),
  `iUserStore` (Missing is the only "no users"; Failed must not be).
- `loadUsers()`/`saveUsers()` (`iUserStore.h`): through a scratch buffer,
  wiped after; anything but Ok leaves the table empty. An empty table
  decodes Ok; xShell treats that as "no logins", not setup.
- `auth_test` (172). 5.0 KB code (M4F, gnu++14 -Os). Used by `xShell`'s
  logins (phase 2, see iDisplay's terminal) and `WebAuth`'s shared table
  (phase 3, below).

### PLCTransport: its own repository now
The PLC tag database (`PlcTagRegistry`), the CIP tag codec and TCP
server, and the tags as JSON for the web server (`PlcTagWebApi`, writes
over HTTPS with logins) moved to
[cgriffis46/PLCTransport](https://github.com/cgriffis46/PLCTransport)
with their history; its CLAUDE.md has their notes. Its `plc_web` is
built on iNetTransport here, found through its `INET_DIR` (default
`../Claude-iTransport/iNetTransport`, a clone next to it): a change to
iNetTransport's `http/` or `tls/` can break it, so build PLCTransport
against it before merging such a change. CIP Safety (CRC-S3, the Base
Format CRC, `CipSafetyCodec`) stays in safeTransport.

### CIP notes
The notes on CIP and CIP Safety are kept in the private repositories that
use them: PLCTransport's CLAUDE.md (CIP tag messaging) and safeTransport's
(CIP Safety). Keep them out of this public repository: the ODVA licence
doesn't allow the specifications to be distributed.

### iNetTransport on the STM32L432KC
- An L432 board has one network interface: the W5500, an ESP-AT module or
  an ATWINC1500, never two. The bring-up firmware's build takes exactly
  one (`BRINGUP_ETH`, `BRINGUP_WIFI`, `BRINGUP_WINC`). A design that needs
  more goes on a bigger STM32.
- The bring-up firmware is the STM32CubeIDE CMake project
  `iNetTransport/examples/stm32l432kc_atwin1500c_bringup` (sources, guide,
  `bringup.cmake`); `examples/stm32l432kc_bringup` builds the same firmware
  from the command line through that `bringup.cmake`. ST's files come from
  the STM32CubeL4 package in `~/STM32Cube/Repository` (newest, or
  `STM32CUBE_L4_DIR`), the startup file included: CubeIDE's empty-project
  startup names vectors differently (`DMA1_CH2_IRQHandler`,
  `TIM6_DACUNDER_IRQHandler`) and a misnamed handler links silently to
  `Default_Handler`. The Wi-Fi network is in a git-ignored
  `Core/Inc/wifi_secrets.h`. On Windows give CMake `-G "Unix Makefiles"`
  or Ninja (it picks Visual Studio otherwise, which can't cross-compile).
- The L432 is most likely the node that sends data out (a transmitter:
  MQTT, `xHttpClient`), not the one that receives or serves. Size new
  features for that. `xHttpServer` is for bigger boards (or
  `maxClients = 1` on an L432).
- RAM: 64 KB. The bring-up firmware with one interface takes about 48.5 KB
  (34 KB of it the FreeRTOS heap); with both it was 54 KB. With the
  ATWINC1500: 48.8 KB RAM (three echo clients), 53.5 KB flash (built here against ST's
  stm32l4xx_hal_driver, cmsis_device_l4, CMSIS_5, FreeRTOS-Kernel and
  CMSIS-FreeRTOS laid out as the STM32CubeL4 package).
- The bring-up's test services (`Core/Src/services.cpp`): a thread per
  service listens; each connection gets a thread of its own (1 KB of
  stack from the FreeRTOS heap), as `xHttpServer` does, up to the
  service's clients at once (four slots in all). The W5500 and ESP-AT
  builds serve one client per service, the ATWINC1500 build three echo
  clients. `BringupServices_test` runs `services.cpp` on the PC over
  `xWifi` and the simulated module (`test/stub_cmsis/cmsis_os2.h`).
  Each client thread logs the stack it used as it ends (`stack N of 1024
  B used`, from `osThreadGetStackSpace()`, after its last log line so
  `log_printf()` counts), and the `[stats]` line keeps the peak for client
  and listening threads. Not measured on a chip yet.
- Between clients, nothing a connection carried rests in RAM after it:
  `winc1500` wipes a socket's receive buffer when its connection ends
  (closed, failed, dropped, the module restarted; also data still being
  read when the socket closed) and its send buffer once the module has
  each message or it is dropped (`buffersClear()` for tests); the
  services wipe a slot's 256 byte buffer as its client ends
  (`services_idle_buffers_clear()`); the bring-up sets
  `configHEAP_CLEAR_MEMORY_ON_FREE` so heap_4 zeroes a freed block (an
  ended client thread's stack; V10.5.0 or later, general knowledge, and
  `services.cpp` warns on an older kernel). From FreeRTOS V11.1.0's source:
  `xNetInterface`'s stream buffers are filled with 0x55 by each reset
  (connect/listen) only because configASSERT is defined; a new stack is
  filled with 0xA5 (the high-water mark is on). Within a connection a
  buffer keeps its last data. Before the send buffer was wiped, a SEND
  carried bytes 16..79 of the message before it between its control part
  and its data (after a join, part of the CONNECT's passphrase and SSID)
  to the module; the simulator counts that (`sendGapDirty`).
- `winc1500<TTransport, SOCKETS>` (`iNetTransport/winc1500`, ATWINC1500 over SPI,
  an `iWifiDevice`): written here, non-blocking, with Microchip's host
  driver 19.5.2 (BSD-3, in Arduino's WiFi101) as the protocol reference.
  Every number in `WincProtocol.h` was printed from Microchip's headers
  compiled for ARM (`test/ref/winc_numbers.c`): their `uint32` is
  `unsigned long`, 8 bytes on a 64-bit PC, so never take layouts from a PC
  build of them. Each access is the command, then its echo, state and data
  header polled a byte at a time (Microchip's "old SPI" path, which
  Arduino uses), each transfer one state; 10 tries with an SPI reset
  between. CRC turned off at start-up. The host says it is 19.5.2;
  firmware before 19.5.0 is refused. One RECV outstanding per socket,
  asked for only while that socket's buffer is empty; replies copied to it
  and RX done at once. Every socket has its own receive buffer (SOCKETS,
  1..7, a template argument), so a reader that falls behind holds up only
  its own socket: with one shared buffer, two echo servers deadlocked
  (A's leftover data in the buffer, B's reply waiting in the module for
  it, A's SEND reply behind B's, A's writes and so its reads stuck;
  `Winc1500_test`'s `testMulti`). One SEND in flight per socket. Listening: a module socket per port,
  accepted connections numbered by the module; 2 ports; a connection the
  module accepts while nobody listens on the port is kept (one per port)
  for the next listen() and closed after 2 s. Each receive buffer
  (`winc_rx_bytes`, 1572) holds the data of any RECV reply, so a reply is
  read whole and released at once: one left half-read in the module keeps
  every later message back, a SEND's reply too. The module
  doesn't rejoin: the driver does, every 5 s, silently. 11.6 KB code,
  about 2.5 KB RAM plus 1572 bytes a socket (7.2 KB with 3; L432, -Os). `test/sim/SimWinc1500.h` answers the SPI byte
  by byte as Microchip's driver expects; `WincRef_test`
  (`-DWINC_REF_DIR=<WiFi101>`) runs Microchip's driver against it with
  their socket functions renamed (`-Dclose=winc_close`...), their
  `nm_bsp.h` copied with 32-bit `uint32`, and their sources without ASan
  (`hif_send` reads 8 bytes from a 4-byte struct). Things the simulator
  had wrong that the cross-check or the tests showed: 0xFF filler before a
  read's F3 header (Microchip takes any 0xFx as the start), a block write
  answered a byte late, a socket freed before the host's CLOSE, the
  session checked on SEND (the host makes up an accepted socket's
  session; the firmware can only echo it).
- On the module (2026-10-31), `net_bringup.py --wifi`: connect and latency
  (9.3 ms median for 32 bytes) passed and echo up to 4000 bytes came back
  whole, but an 8 KB echo stalled after 1280 bytes (a 1460 byte segment in
  a 1400 byte buffer, the SEND's reply held behind the rest) and the churn
  test's first connection was closed at once (accepted by the module
  between the echo service's close and its next listen()). Both fixed
  here (the 1572 byte buffer, the backlog of one), with
  `Winc1500_test`'s `testFlood` and listen checks; re-run on the module the
  same day: connect (24.1 ms median, 891.6 ms worst once, not chased),
  echo of 13 sizes from 1 byte to 16 KB, latency (9.5 ms median) and 50
  connect/echo/close cycles all passed. Then a lost network, twice: the
  access point's firmware update (about 4 min) and, 10 s after that
  rejoin, its "disable" button (about 100 s). The
  driver rejoined by itself both times, DHCP and the module's time again
  each time, no restarts or SPI retries (seen only on the stats line: the
  bring-up logs no link changes). `net_bringup.py --wifi` afterwards: all
  four passed (connect 13.2 ms median, 550.5 ms worst; latency 9.4 ms
  median; echo to 16 KB; 50 cycles).
- `winc1500` run on a module (2026-10-28): the NUCLEO-L432KC bring-up with
  Adafruit's ATWINC1500 breakout (chip 0x1003A0, rev 3A0), firmware
  19.6.1, SPI at 2.5 MHz (`WINC_SPI_PRESCALER=SPI_BAUDRATEPRESCALER_32`):
  module ready in 302 ms, joined (WPA2) in 122 ms, DHCP, DNS
  (`pool.ntp.org`), the module's NTP time, echo listening on :7; no SPI
  retries or restarts in the first minute. Not yet on the module: TCP
  data either way (`net_bringup.py`), an accept, transfers over 248
  bytes, rejoining, a lost network. The breakout came with 19.4.4, which
  the driver refuses (19.4's DHCP message is 16 bytes): updated to
  19.6.1 with Arduino's WiFi101 firmware updater (its FirmwareUpdater
  sketch on a Feather 32u4: CS 10, IRQ 3, RST 11, EN and WAKE on 3V,
  `WiFi.setPins()` first in `setup()`; it also wrote one root
  certificate, 324 bytes at flash 0x4000). Faults found on the way:
  `Stm32HalSpiBlockTransport` sent the buffer's old bytes on MOSI while
  reading, which the module takes as commands (fixed in #65); MOSI and
  MISO touching on the breadboard (MISO a copy of MOSI); the SSID's case.
  Before the fix, the module answered with RST tied high but never with RST
  on A2; that wasn't isolated, and A2 works now.
- Microchip's driver (WiFi101 on the Feather, 4 MHz) captured against
  firmware 19.6.1 and decoded (2026-10-28). Everything `WincProtocol.h`
  says about what the bring-up uses matches: boot (efuse bit 31, boot ROM
  0x10ADD09E, gp1 0x102, start 0xEF522F61), the host version 0x13521352
  (WiFi101 also claims 19.5.2), tstrM2mRev (19.6.1 needs a host of 19.3.0
  or later), the HIF registers and steps (0x108C, 0x1078 polled, 0x150400,
  0x106C = address << 2 | 2; 0x1070 bit 0 cleared, 0x1084, RX done = bit
  1), connect (108 bytes: passphrase @0, security @65, channel @68, SSID
  @70, no-save @103), the connection state (state, error), DHCP (20 bytes,
  lease @16), DNS (the name with its NUL; the reply 68 bytes, the address
  @64), the system time (8), accept (12: listening socket @8, the module's
  socket @9), recv (8) and its reply (16; the data at body + offset @10),
  send (16; the data 80 bytes after the body; one byte written as two),
  the send reply (8), session IDs echoed. With the CRC off a block read or
  write is C8/C7 + a 3-byte address + a 3-byte size, and after a block
  write the module answers 00 C3 00. WiFi101 differs harmlessly: no-save 0
  (ours 1), a message's header and body in two block writes and the F3
  token in a CS window of its own (ours in one: the module takes it),
  data in 248 byte pieces, an SSL cipher list (group 5) set at start-up,
  and the module's GPIOs (0x20100/0x20108, likely its LEDs) driven.
  WiFi101's `getTime()` on the 32u4 seemed to count from 2000 (AVR's
  epoch), not 1970; the module's time itself was right. Not captured:
  bind, listen, close. The captures and decoders weren't kept here.

### iNetTransport on the STM32F207 (and ESP32)
- The F207 has its own Ethernet MAC and runs lwIP (CubeMX). The same
  interfaces, web server and clients run on it through
  `sockets/SocketNetDevice` built with `INET_SOCKETS_LWIP`, with
  `hw/lwip/LwipNetif` reading the netif. The PLC tag database
  (cgriffis46/PLCTransport) and its web API live on this board.
- `NetSockets.h` undoes lwIP's `LWIP_COMPAT_SOCKETS` macros (`connect`,
  `poll`, `close`...), which otherwise rewrite our methods of those names.
- `Lwip_test` builds lwIP 2.2.1 for the PC (its Unix port, loopback netif)
  when iNetTransport is configured with `-DLWIP_DIR=<lwIP source>`
  (`git clone --branch STABLE-2_2_1_RELEASE https://github.com/lwip-tcpip/lwip`).
- HTTPS (`tls/MbedTlsServer`, mbedTLS 3.6, `-DMBEDTLS_DIR`) and logins
  (`http/WebAuth`, PBKDF2 via `tls/WebPassword`). PLC tag writes need an
  operator's session, the CSRF token and an allow-list entry
  (PLCTransport's `PlcTagWebApi::Config`). Two locks matter: the TLS server's and
  WebAuth's (`TlsFreeRtosLock`). mbedTLS's ticket code gets the raw
  generator, because it already runs under the TLS lock.
- `Tls_test` needs curl and openssl. PLCTransport's
  `PlcWebSecure_test --serve 120` plus its `web/test/ui_test.cjs` drives
  the built-in page in headless Chromium.
- The UI's files: `storage/` has `SpiNorFlash` (blocking, on an
  `iBlockTransport`; `powerDown()` puts the chip in deep power-down and the
  next access wakes it, waiting at least 1 ms by `Config::now` for tRES1;
  `begin()` reads the ID again after a second wake if the first finds no
  chip, for tVSL. Numbers from Winbond's W25Q32JV Rev I and W25Q32RV Rev E
  datasheets, the owner's: the RV replaces the JV, same ID EF 40 16, QE
  fixed at 1 on every RV part, so /WP and /HOLD are IO2/IO3), `LittleFsNor` (LittleFS v2.9, `-DLITTLEFS_DIR`,
  `LFS_NO_MALLOC`), and `HttpLittleFsFiles`/`HttpFatFsFiles` (FatFs comes
  from the CubeMX project; `-DFATFS_DIR` only builds the host test,
  `git clone https://github.com/STMicroelectronics/stm32_mw_fatfs`).
  `http/HttpFileAdmin` uploads in 1 KB pieces into a hidden `.part`,
  then commits. A file open for reading is never replaced or removed:
  stores report `busy()`, and `hold()` keeps new readers out while
  HttpFileAdmin waits (`Config::sleep`). Neither file system protects a
  file that is only being read. One lock interface, `inc/iLock.h`, which
  `WebAuth::Lock` and `MbedTlsServer::Lock` now alias.
  `StorageWeb_test --serve 120` plus `storage/test/files_ui_test.cjs`
  drives `/files.html` in Chromium.

### iNetTransport: captive portal, run-time users, device certificate
For a Wi-Fi device's secure setup (first user: the hydroponics bucket's
ESP32-S3, hydroponics-projects' `dwc-bucket-8in/firmware`; the owner's
choices of 2026-10-27: a random AP password per device, HTTPS everywhere,
the AP back only by a gesture at the box).
- `dns/CaptiveDns`: an `iUdpResponder`. Every A/ANY query of class IN gets
  the portal's address (TTL 10 s). Other types get no data and no error.
  Another opcode is NOTIMP; anything but one question is FORMERR.
  Responses, short datagrams and unreadable names (pointers in the
  question, labels over 63, names over 255) get nothing. EDNS is dropped.
  `setAddress()` takes an atomic. `CaptiveDns_test`: hand-made queries,
  `DnsClient`, and glibc's `res_nquery`/`ns_parserr` over a socket.
- `sockets/SocketUdpServer`: any `iUdpResponder` on a UDP socket bound to
  one address (the AP's) through `NetSockets.h`. `pump(timeoutMs)` uses
  `netsock::selectWait()`, new, so it never spins. `end()` works from any
  thread. `Lwip_test` runs `CaptiveDns` through it on lwIP 2.2.1.
- `http/CaptiveRedirect` (`HttpRedirect.h`): port 80. While active, a Host
  that isn't the device's own (an IPv4 address, `.local`, the names given)
  gets a 302 to the portal URL, uncached. Those are the OS probes and any
  page. The rest goes to HTTPS via `HttpsRedirect`. A request without Host
  never gets that far: HttpConnection answers 400.
- `provision/WifiProvisioner` (pure logic, `inet_provision`): Off /
  Station / AccessPoint / Both from what happens.
  - No credentials: the AP, untimed.
  - The gesture: the button pressed within 10 s of `begin()` and held
    5 s. That gives `setupMs` 10 min, extended by `setupMs` while a client
    is on, up to `maxSetupMs` 30.
  - Held to 15 s: `takeFactoryReset()` says so once.
  - Credentials saved with the AP up: it waits for the station's address,
    then 10 min more, within the cap.
  - Never back on station failure.
  - `nextWakeMs()` for an event-driven owner.
  - `provision::makePassword()`: 56 characters with no look-alikes,
    rejection sampled; 8..63 long.
  - On an ESP32 the button is GPIO0, a strapping pin: held through reset
    it is the ROM's download mode, so the gesture starts after power-up.
- `hw/esp32/EspIdfWifi` (ESP-IDF v5.3.2):
  - `apply(Mode)` sets the mode, the AP's config (WPA2-PSK, `ssid_len`,
    `max_connection`) and the station's (WPA2 or better, open only
    without a password). It starts the radio once.
  - A station added to a running AP joins at once; `STA_START` does
    otherwise.
  - Retries every `retryMs` from an esp_timer, which Off disarms.
  - Events (StationUp with the packed address, StationDown, ApClients,
    ApUp, ApDown) go to a callback, run in ESP-IDF's event task.
  - `setApPassword()` takes the password after `begin()`: a device makes
    its own once the radio runs (esp_random.h: truly random only with
    Wi-Fi or BT on).
  - `platform()` for SocketNetDevice keeps reporting the AP's address
    while the AP is up. A changed address makes SocketNetDevice drop every
    socket, the setup browser's included.
  - `hw/esp32/EspIdfSettings`: NVS, one namespace. A blob's size is read
    first, so nothing is ever cut. Every set commits. `begin()` erases the
    partition when ESP-IDF says it must.
  - `esp32_wifi_test`: stand-in ESP-IDF headers in `test/esp32/sim`, names
    and fields copied from v5.3.2. The radio, the event task, the timers
    and NVS are simulated in `SimEsp32Wifi.h`, from general knowledge of
    ESP-IDF's behaviour.
- `tls/DeviceCert::make()`: a P-256 key and self-signed certificate,
  both PEM, made on the device.
  - v3, CA:FALSE, digitalSignature, serverAuth.
  - subjectAltName DNS names and IPv4 addresses, in the order given:
    mbedTLS writes the list backwards, so it is linked backwards.
  - A 16 byte serial, 2025..2049 by default (no clock at first start).
  - The CN, DNS names and dates are checked here, because mbedTLS only
    checks the dates' length.
  - Needs `MBEDTLS_X509_CRT_WRITE_C`, `PK_WRITE_C`, `PEM_WRITE_C` (now in
    `inet_mbedtls_config.h`; ESP-IDF's default has them). ESP-IDF defines
    `MBEDTLS_PLATFORM_MEMORY` (esp_config.h), so `TlsFreeRtos.h` compiles
    there, but don't call `tlsUseFreeRtosHeap()` on it.
  - `DeviceCert_test` checks it with openssl, and `Tls_test` serves one to
    curl and s_client. Curl for a name that isn't localhost needs
    `--noproxy '*'` here: `HTTPS_PROXY` is set in this environment.
- `WebAuth`: users at run time.
  - `setUsers()` copies the table, ends every session and clears
    lockouts. `Config::users` is copied too, and a bad table gives no users.
  - `login()` copies the user under the lock and checks the password
    outside it. A login checked across a change is refused, and nothing
    is counted against the new table.
  - With no users, logins answer 503.
  - `WebPassword::makeUser()`: a fresh salt and the PBKDF2 hash.
  - PLCTransport (9/9 with MBEDTLS_DIR) and safeTransport (26/26) were
    run against these changes.
- `WebAuth` on the shared table (phase 3 of the terminal login; the owner's
  choice of one table for terminal and web): `Config::table` (iAuth's
  `auth::UserTable`, the one `xShell` uses), `Config::tableLock`,
  `Config::checkStep` (iterations a step, 1000).
  - `setUsers()` refused; `Config::users`/`verify` unused. Roles are
    WebRole's values (static_assert).
  - A login: under WebAuth's lock and the table's, the counts are cleared
    if the table's generation moved since the last login, and
    `PasswordCheck::begin()`; the hash with no lock; `finish()` under the
    table's lock. A right password for an entry changed meanwhile: 401
    "users changed: log in again".
  - A failure is charged only if the table didn't change during the check
    (and still hasn't); a success clears the count of the user found again
    by name (an index from the old table can name someone else once another
    login has moved the counts on: the test caught that).
  - A session holds the name, role, the hash's first 8 bytes and the table
    generation; at each request, if the table moved, the user is looked up:
    gone or a different hash ends the session (wiped), else the role is
    taken (a promotion or demotion applies at once).
  - Lock order: WebAuth's, then the table's; never the reverse.
  - `inet_http` links `iauth`, found in `http/CMakeLists.txt` (`IAUTH_DIR`,
    default `../../iAuth`): PLCTransport adds that folder alone.
  - `WebAuthTable_test` (32; TSan, ASan/UBSan): its table lock can run a
    hook before or after it's taken (a change during a check, another login
    on another thread in between) and measures how long it's held (under a
    tenth of a 20000-iteration login). 12 deliberate breaks, 11 caught; not
    the re-check between the hash and the count (needs a login in that
    window). 4.4 KB code (3.5 before), 2580 bytes a WebAuth (2212 before),
    M4F gnu++14 -Os. PLCTransport 9/9 and safeTransport 27/27 against it.
    Not run on a board; the bring-up's WebAuth (HTTPS) and the store are
    phase 4.

### iNetTransport: Modbus TCP server (reads only)
The owner's choices (2026-12-15): our own server on the MCU (the L475 first),
not on the Wi-Fi module; reads only for now, because Modbus TCP has no
authentication. Modbus/TCP Security (TLS on port 802, mutual X.509, the role
in a certificate extension) is the way to writes later; from general
knowledge, not read here. Never map a safety output.
- `modbus/ModbusTcp` (`mbtcp::`, `inet_modbus`): `aduLength()` frames the
  stream (MBAP: transaction, protocol 0, length 2..254, unit; -1 is a frame
  nothing can follow), `handleAdu()` answers one ADU into a 260 byte buffer.
  01/02 bits (1..2000, LSB first), 03/04 registers (1..125); any other
  function 01; a quantity out of range or a PDU not 5 bytes 03; past 65535
  02. Big-endian (Modbus's order, not CIP's). The unit is echoed, not
  checked. Numbers general knowledge of the Modbus specs (not read here),
  checked against pymodbus.
- `ModbusTagMap` (an `iModbusData` over an `idisplay::iTagSource`):
  `TagEntry{table, address, type, tag, scale}`, at most 64; `check()`
  (names, scale, overlap, past 65535). Handles found on first use and cached
  (atomics). A read with any unmapped address in it is 02 before a tag is
  read; a tag that can't be read 04; integers value x scale, rounded half
  away from zero, 04 if out of range; Float32 NaN passed, infinity 04; a Bool
  in a register 0/1, a number in a bit nonzero. 32-bit values high word
  first (`highWordFirst` false swaps); half of one may be read.
- `hw/freertos/xModbusTcpServer` (compiled by the application): one
  connection a thread (run several for several clients); `Config{port 502,
  idleTimeoutMs 60000, writeTimeoutMs 2000}`; a bad frame closes the
  connection; an ended listen pauses 200 ms. Stats: accepted, requests,
  exceptions, badFrames, timeouts, listenEnded. Stack 1.5 KB.
- Cortex-M4F gnu++14 -Os: 2.6 KB code, 272 bytes a map, 56 a server.
- Tests: `modbus_tcp_test` (60) and `xModbusTcpServer_test_linux` (36,
  `linux_rtos` + SocketNetDevice; pymodbus via `modbus/test/modbus_client.py`
  when importable, else skipped). Not run on a board.

### iNetTransport: UDP responder and NTP server
- `iUdpResponder` (`iNetTransport/inc`): `respond(from, port, buf, len, cap,
  nowMs)` answers a request in place, in the driver thread; one reply at most.
- W5500: `w5500_param_t::responder`/`responderPort` put it on the socket
  below the service socket (6, or 7 without one); `socketCount()` drops by
  one. `_udpSock` says which UDP socket the `svc_*` states are on; the reply
  is sent from `svc_rx_done`, before anything else can reuse `_chunk`. A
  request waits on the chip while the last reply's SEND is in flight.
- `NtpServer` (`iNetTransport/sntp`): server mode only (mode 3 in, 4 out,
  versions 1-4, 48 bytes; control and private modes ignored). `Clock::ntpNow()`
  read on receive and transmit. Reference behind a sequence counter so
  `setReference()` may run on another thread. Not synchronised: leap 3,
  stratum 16, refId INIT.

### iNetTransport: the ISM43362 (B-L475E-IOT01A Wi-Fi)
The owner's plan (2026-12-06): the B-L475E-IOT01A on FreeRTOS with its
Wi-Fi, then its QSPI flash (MX25R6435F) with LittleFS, the web HMI and
datalogging, merged with the simulated ISS; Bluetooth later. Driver first,
then a bring-up firmware (written, not run on the board yet: below).
- `ism43362/inc/iEsWifiBus.h`: the bus the module needs, implemented by
  the platform (`Stm32EsWifiSpiBus` on SPI3, below: CS PE0, RST PE8, WAKEUP
  PB13, DRDY PE1/EXTI1, from ST's es_wifi_io.c; SPI3 is shared with the
  SPIRIT1 and the SPBTLE-RF). READY's level and a count of its rising edges
  (a command's answer is the rise after the command's window, as ST waits
  for it), reset, `esBeginWrite`/`esBeginRead` (one chip-select window each;
  a read takes 16-bit words while READY is high, the rest past `max`
  dropped and flagged), a wake hook. 16-bit SPI, mode 0, MSB first, bytes in
  memory order (ST's and Zephyr's way; an 8-bit SPI would swap pairs: an
  inference).
- `eswifi::Ism43362` (`ism43362/src`, a plain class, not a template: the
  bus is injected): `poll(nowMs)` runs one command at a time. A command
  waits for READY, is padded to an even length with 0x0A, and its answer is
  read after READY's next rise. An answer is OK when it ends "\r\nOK\r\n> "
  after the 0x15 padding, ERROR when it holds "ERROR", else Other. Start:
  RSTN 10 ms, 500 ms, the prompt read without a command, I? (firmware), Z5
  (MAC). Join: C1, C2 (left out for an open network), C3 (`security`, 4
  WPA/WPA2, or 0), C4=1, C0 (the address third from the end of "[JOIN   ]
  ssid,ip,0,0"), C? (mask, gateway, DNS counted from the end, so an SSID
  with commas is harmless). Joined: CS and CR every `linkPollMs`; CS 0 is a
  lost link (every socket Failed, LinkDown), joined again every `rejoinMs`
  without JoinFailed (that's only for the join() asked for). MR every
  `msgPollMs`; "Accepted" makes the listening sockets look with P? at once.
  Sockets 0..3: P0 only when another socket was selected (forgotten at each
  reset). Client: P6=0, P5=0, P1=0, P2, P3, P4, P6=1 (Zephyr's order).
  On the board the web page loaded with one client (2026-12-08); a second
  server on the same port answered "[TCP SVR] Could not create TCP socket"
  (the bring-up's WEB_CLIENTS is 1), R0 on a connection the peer dropped
  answered "-1" and ERROR, and messages waiting for MR came at the start of
  other answers (P?'s, and CS's, which then read as a lost link; C0 then
  answered "Already connected!"): they are taken off every answer but MR's,
  a scan's and R0's. A connection the module took and lost before P? saw it
  seemed to end the server (port 80 shut): an "Accepted" for a listening
  socket's port with no peer at the next P? makes it listen again. Its web
  connections close after one request (WEB_REQUESTS_PER_CONNECTION).
  Server: P6=0, P5=0, P1=0, P2, P8=`backlog` (1), PK=1,`keepAliveMs` only when
  not 0 (default 0), P5=11. Inventek's multi-accept recipe (6 and 3000; ST's
  too) was the default for a day: on the board (2026-12-16, four web_load
  clients) its server then stopped taking connections after "[TCP SVR] Error
  getting IP address of connected TCP client" until a module reset (P? still
  said it ran, CR took 1.5 s; a rejoin set it up the same way and didn't
  help), while 1 and no PK served 125 a minute and recovered. The module
  announces connections ("Accepted <ip>:<the client's port>") either way (P6=0 and P5=0 only when that
  socket runs a client or server: on the board's C3.5.2.7, 2026-12-08, P5=0
  on any socket answered "[TCP TSK] Killed" and stopped another socket's
  server). A served connection ends with P5=10 and the module's server
  listens on (`keepListening`, ST's WIFI_StartServer/CloseServerConnection);
  the next listen() on that socket and port sends nothing; a listen on
  another port, a connect() or closing a listen stops it with P5=0; a
  close() of the already closed socket leaves it (xClient closes again after
  the peer's close). Ending every connection with P5=0 and starting again
  with P5=1 took no connection after the third start on the board
  (2026-12-08; `keepListening = false` does that still). P5=11/P5=10 are
  ST's; run on the board (2026-12-08: hundreds of connections on one start).
  After a P5=10 nothing goes to the module for `releaseSettleMs` (300, a
  guess): on the board (2026-12-08) a P? 1 ms after it, with a second
  browser's connection waiting, was never answered (READY low, no rise) and
  the module was reset; with one browser it never happened.
  While a server listens, every P? goes right after an MR (a P0 between
  allowed), as ST's ES_WIFI_WaitServerConnection does ("mandatory to flush
  MR async messages"; `msgBeforePeer`, default on): with the settle in, a
  P? about 1 s after a P5=10, with no MR before it, still froze the module
  on the board now and then (2026-12-08). That an unread "Accepted" is the
  cause is a guess (`SimIsm43362::peerFreezeWithMsg` models it, made up).
  One more command a poll (every 250 ms while listening).
  P? only after an "Accepted" for the socket's port (or naming a port of
  none of our servers: with P8=6 and PK=1 the board, 2026-12-16, gave the
  client's own port; such one never starts a listen again) (MR every
  `acceptPollMs`, 250, while a server listens; the board's module says
  "[TCP SVR] Accepted <ip>:80"), or `peerBackstopMs` (2000) after the last
  (0: every 250 ms, as before). One that came while the socket served a
  connection, or after its P5=10, sends a P? when it listens again. Why: the
  board's reset logs (2026-12-08..14) held 16 hangs outside the access
  point, every one a P? left unanswered (READY low), never an MR or an R0
  though both went as often or more, with or without the UDP echo's socket
  switch (P0=3, R0, P0=0, MR) before it. About a sixth of the P?s in the
  test's minute of browsers (31 against 170), accepts within ~250 ms
  (`stats().peerPolls`, `peerOnAccept`). That P? itself is the risk is an
  inference from those logs; the module's rate isn't known
  (`SimIsm43362::peerFreezeEvery` hangs every Nth, made up). On the board
  (2026-12-14) no P? followed an "Accepted" (0 of 111): accepts all waited
  for the backstop, so the bring-up sets it to 500 ms (92 P?s a minute in the
  test, against 170). `acceptsInMr`/`acceptsAhead` and `Answer::msg` (the
  messages taken off an answer's front, to the tap) show where they go.
  After a lost link without a module reset (CS 0, C0's "Already connected!",
  CD), or a refused server start, the next set-up sends one P5=0 first (the
  module may keep a server the driver forgot; a guess from the board's error
  flood after a rejoin) and fails the other server sockets with it
  (`stats().cleanups`). That P5=0 turned out not to be enough (the board,
  2026-12-14, up 27.7 h: an R0 error, a CS misread, C0 "Already connected!",
  CD, C0, then every P5=1 and P5=11 answered "[TCP  RC] Already Connected"
  for good, P5=0 between them, the web server never back; as on the access
  point): `Param::staleStartResets` (2) such refusals in a row reset the
  module (`stats().staleResets`, faultTap step "answer (Already
  Connected)"); a single refusal still gets the P5=0 and a retry.
  `SimIsm43362::rejoinStaleSockets` models it (off by default).
  The in-a-row count is per socket now, and `staleWindowCount` (6) such
  refusals within `staleWindowMs` (30 s) on any sockets reset it too: on
  the board (2026-12-15, four web clients, link up) P5=11 and the
  responder's P5=1 were refused in turn for minutes, starts working between
  them, and the shared in-a-row count never reached 2
  (`SimIsm43362::staleAlternate`; `stats().alreadyRefused`).
  `join()` (2026-12-17): the network already joined (same SSID and
  passphrase, a station, link up) sends nothing and reports LinkUp again
  (`stats().joinsKept`); on the board a `wifi join` of it went CD and C0 and
  every server start was refused until the refusal window reset the module.
  Another network on a module that has joined or run sockets leaves by a
  module reset, as into the access point (`stats().joinResets`); a new
  passphrase for the same SSID still goes CD and C0.
  Two TCP servers at once (2026-12-19, the L475 bring-up's web on 80 and
  Modbus on 502): the module seems to give a new connection to whichever
  server's P? asks first, whatever its port. Modbus clients were answered
  with web pages, browsers read by the Modbus server, and once (a trace) one
  browser connection (its client port 59332) was shown by P? on both
  sockets, served and let go (P5=10) by each, after which the module took no
  connection for minutes (ping answered, TCP connects timed out; it came
  back by itself). The driver can't tell the servers' connections apart
  ("Accepted" names the client's port, P? the socket's own), so one TCP
  server at a time on this firmware. `Param::doubleClaimMs` (10 s) limits
  the damage: a P? showing a peer (address and client port, field 5)
  another socket holds or let go of within it resets the module
  (`stats().doubleClaims`, faultTap step "answer (a peer on two sockets)";
  `SimIsm43362::mirrorTo`, `showPeer()`, made up).
  Inventek's C6.2.1.11 image decompiled (Ghidra, 2026-12-15; the owner's
  copy, kept outside the repositories): "Already Connected" means the
  selected socket's slot holds a handle; P5=0 and P6=0 free it (P5=0 then
  waits 500 ms before answering); every P5/P6 acts on the socket P0 last
  selected. So a refusal also makes the driver send P0 again
  (`SimIsm43362::ignoreSelects`, `busyAlreadyConnected`). The same image's P?
  in P5=11 mode calls into its lwIP stack (MSG_PEEK recv, SO_ERROR,
  getpeername) and can close the client: a plausible reason the hangs were
  always on P?. The board's C3.5.2.7 may differ.
  A peer is seen when P?'s second
  field isn't 0.0.0.0 (ST's test; ST's own code disagrees on what that field
  is, so only that is relied on). Close: P6=0, P5=10 or P5=0. Receive: R1 (room in
  the host, at most 1460), R2 (`readWaitMs`), R0; data delivered and R0
  again at once, else every `rxPollMs`; an R0 answer with neither OK nor
  ERROR is the peer closing (Closed), ERROR fails it. Send: S2 then
  "S3=nnnn\r" and up to 1200 bytes in one window ("-1" fails it). R1, R2
  and S2 are sent when the value or the socket changed: per socket or once
  for all, the module's behaviour isn't known and both are tested. A socket
  gives up its turn only after an R0 or S3 (otherwise two sockets' R1s undo
  each other for ever: found by the test). D0 for DNS; `requestTime()`
  false; `configure()` with a static address refused (Failed). A command
  without an answer in time, or a failed transfer, resets the module
  (every socket Failed, LinkDown, Failed; joined again by itself).
  Requests carry a generation, so an answer for one superseded (a close
  during a connect) is ignored. 6.3 KB code, 3.4 KB RAM (M4, gnu++14 -Os).
- `test/sim/SimIsm43362.h`: the module byte by byte as an `iEsWifiBus`
  (READY falls a tick after a write and rises with the answer, then again
  once it's read; misuse counted: writes or reads while READY is low or
  early, odd lengths, junk after a command, R0 before R1, S3 before S2),
  with APs, a DNS table, echo and sink servers, clients connecting in,
  peers sending and closing, a lost link, and faults (absent, hang, a read
  that never ends). Options for the guesses: `perSocketSettings`,
  `shortEmpty`, `closedAnswer`. Takes ST's P5=11/P5=10, P9 and PK too.
- `Ism43362_test` (203 checks; 17 deliberate breaks caught) and
  `Ism43362Ref_test` (35, `-DISM43362_REF_DIR=<STM32CubeL4>/Projects/B-L475E-IOT01A/Applications/WiFi/Common`):
  ST's es_wifi.c over the same simulator through stand-ins for its
  es_wifi_io.c (chip-select low from a command through S3's data, as ST's
  SendData leaves it). It showed that R0's answer for a closed connection
  must be at least 8 bytes after its "\r\n" for ST to see it (shorter is
  ST's I/O error); the text the module sends is still a guess.
- Not verified (Inventek's command reference couldn't be read here; ST's
  and Zephyr's code are the reference): R0's answer for a closed
  connection, S3's answer beyond "-1", P?'s fields, C0's answer when a join
  fails, every timing, whether R1/R2/S2 are per socket, what P9 and PK do,
  whether a P5=1 server takes a second client after the first leaves. Not
  run on a module.
- Access point and a UDP responder (2026-12-08, for the captive portal; the
  owner's choices: the AP's password random per device, plain HTTP inside
  its WPA2). `iWifiDevice::startAccessPoint(ssid, passphrase, channel)` and
  `accessPoint()` (defaults refuse). The ISM43362 as ST's
  `ES_WIFI_ActivateAP`: `AS=0,<ssid>` (ST writes "AS=0, " with a space;
  Zephyr none: we follow Zephyr there), `A1=` `Param::apSecurity` (3, ST's
  WPA2) or 0 when open, `A2=` (left out when open, as Zephyr), `AC=`,
  `AT=` `apMaxClients` (2), then (`Param::apStart`) Zephyr's `Z6=`
  `apAddress` (192.168.10.1, a guess) and `AD`, OK enough, the address
  Z6's unless the answer has a "[JOIN   ]" line (the default since the
  board, C3.5.2.7, 2026-12-08: ST's `A0` brought the AP up, a laptop
  joined, but never answered, READY low for 20 s, and the module was reset
  each time, 8 times in a row), or ST's `A0`, the address from its
  "[JOIN   ]" line (/24 assumed; gateway and DNS the same address), then
  addressChanged and LinkUp. On the board (2026-12-08) `AD` answered OK and
  the AP stayed up at 192.168.10.1 (a phone got 192.168.10.100). After `CD`
  from a network where sockets had run, every `P5=1`/`P5=11` on the AP was
  refused "[TCP  RC] Already Connected" (P5=0 didn't clear it): a module
  that has joined or run a socket since its reset (`_usedSinceReset`) is
  reset before the AP starts (`SimIsm43362::apStaleSockets` models it). No CS/CR on the AP, RSSI 0. Phones given an address ("[AP DHCP]
  Assigned <mac> to <ip>", in MR answers or ahead of others) are counted
  (`stats().apAssigned`). `join()` ends the AP with a module reset (no
  command to stop it is relied on: Zephyr's `AE` wasn't tried); `leave()`
  on the AP is a planned reset too, then Ready with no link. A2's
  passphrase is kept out of every tap, as C2's.
  `Param::responder` (an `iUdpResponder`, `responderPort` 53): the
  driver keeps socket 3 for it (`socketCount()` 3), and sets up a UDP
  server there whenever the link is up: P0=3, [P5=0], P1=1, P2=port, P5=1
  (Zephyr's; ST's server sends P8 and P5=11). Each datagram: R1 (1460), R2,
  R0 (one datagram an answer, as ST's ReceiveDataFrom assumes), MR, P?; the
  sender's port from P?'s field 4 and its address from field 3 or 1,
  whichever isn't the module's own (ST's two readers of P? disagree on
  them, see above); `respond()` in place in a 512 byte buffer (bigger
  datagrams dropped, `udpDropped`), then P4=port, P3=ip, S2 (if changed),
  S3 (ST's SendDataTo; its own comment doubts the module follows P3/P4
  without restarting the socket). An R0 ERROR or a refused P5=1 starts it
  again after `responderRetryMs` (1000) with P5=0 first; so does a lost
  link without a module reset (the server may live on). While a link is
  lost but not yet noticed, P5=1 is refused once a retry. Stats:
  `udpIn`, `udpOut`, `udpDropped`, `udpStarts`. 2.8 KB more code (11.8 KB
  of `eswifi` linked, M4F gnu++14 -Os), 576 bytes more RAM (4072 an
  instance). `SimIsm43362`: AS/A1/A2/AC/AT/A0 (the AP at 192.168.10.1),
  AE, `apClientJoin()`, UDP servers with datagram queues
  (`udpSend()`/`udpSent`), P? with the peer in field 1 and the module's
  own address in field 3; `errors` (why each ERROR). `Ism43362_test` 800 (2026-12-19; 30 for the double claim, 3 breaks caught; 15 for AD/Z6 and the silent A0, 12 for the reset into the AP)
  checks (46 AP, 50 UDP, 3 more in the fault tap), 10 deliberate breaks caught (two only after
  checks were added for them: a hang on A2 seen by the fault tap, and a
  leave/join that restarts the responder); `Ism43362Ref_test` 59: ST's
  `ES_WIFI_ActivateAP`, `WaitAPStateChange` ([AP DHCP]: the MAC and address
  as ST reads them), a UDP `StartServerSingleConn`, `ReceiveDataFrom` and
  `SendDataTo` on the same simulator. Inventek's AT command manual
  (DOC-UM-20035-4.3, v4.4; the owner's copy, 2026-12-08): `A0` blocks while
  the module's own setup page runs (AP, DHCP, DNS, web server) and answers
  "[JOIN ] SSID", "[DHCP ] ip", OK once a network is picked there, joining it
  and shutting the AP (ctrl-q 0x11 ends it); `AD` runs a minimal "CSO" web
  server of the module's own (on the board it answered port 80 with a 404
  while our server listened there: our pages need another port on the AP);
  `AE` ends either. No command to turn those web servers off is listed.
  `Param::apStartTimeoutMs` (20 s) lets A0 wait for its page. On the board
  (2026-12-08) the page listed networks (Join, Other, Direct Connect, WPS);
  picking one joined it and A0 answered in C0's form: the driver is then a
  station, reads C? (the passphrase between the [JOIN] SSID and the security
  field) and calls `Param::provisioned` (`stats().provisioned`). A wrong
  passphrase picked there (2026-12-09) ended A0 with ERROR after about 100 s
  (an "[AP     ] SSID: ..." line); the driver, still wanting the access point,
  started it again after `rejoinMs` (the next A0 answered "[WEB SVR] Server
  started"), and the next pick joined and was stored (`testPageJoin`). Not verified: none of it on a module;
  whether the module keeps ST's space in "AS=0, " (the simulator drops it),
  the AP's address and subnet, A0's answer beyond ST's parse, whether R0
  hands one datagram at a time, which P? field is the sender's, whether
  P3/P4 redirect S3 on a UDP server, what a lost link does to a UDP server.
- `hw/stm32/Stm32EsWifiSpiBus` (iNetTransport's `hw/stm32/{inc,src}`,
  compiled by the application): `iEsWifiBus` on a HAL SPI set to 16-bit
  words, and a `BusTransport` (privately), so itransport's
  `Stm32SpiItCallbacks.cpp` ends its transfers. A write: chip-select low, 15
  us (ST's delay, on the DWT counter, also bounded by a loop count), one
  `HAL_SPI_Transmit_IT`. A read: a `HAL_SPI_TransmitReceive_IT` of one word
  (0x0000 out), the next started from `ContinueTransfer()` in the interrupt
  while READY is high; past `max` words are dropped (truncated), past
  `kDrainWords` (2048) more the read fails; READY low when the window opens
  is an empty read. `WaitForTransfer()` only looks (`esBusy()` never waits).
  `esReset(true)` aborts a transfer still in flight (`HAL_SPI_Abort`) and
  lands it failed. `onReadyRiseFromIsr()` from the application's
  `HAL_GPIO_EXTI_Callback`. `wakeHigh`: ST drives WAKEUP low, Zephyr high.
  No bus mutex and no data size switch, so SPI3 can't yet be shared with the
  SPIRIT1 (8-bit). `Stm32EsWifiSpiBus_test` (77 checks; 9 deliberate breaks
  caught): the real source and callbacks over a stand-in HAL
  (`ism43362/test/stub_hal/main.h`, the L4 HAL's signatures; the completion
  callback may start the next transfer, as ST's SPI_CloseRxTx_ISR sets the
  state READY first) and a wire that carries the words to `SimIsm43362`,
  with `eswifi::Ism43362` on top.
- STM32_L475_Examples' `b_l475e_iot01a_st_trace` (`README.md`): ST's WiFi_HTTP_Server
  from the STM32CubeL4 package, unchanged, with `trace.c` linked in by
  `--wrap` (SPI_WIFI_SendData/ReceiveData, __io_putchar, WIFI_Connect): every
  command and answer on USART1 with times, from an 8 KB ring in SRAM2 (ST's
  script leaves ~0.9 KB of SRAM1) emptied by USART1's TXE interrupt. ST's
  server loop is WaitServerConnection (MR, P?, 100 ms) then P5=10, one
  connection at a time. The owner runs it to give a log of ST's own code on
  the module. Built, not run.
- STM32_L475_Examples' `b_l475e_iot01a_bringup` (CMake, FreeRTOS + CMSIS-RTOS2,
  `README.md`): 80 MHz MSI+PLL trimmed by the LSE, HAL tick on TIM6, log on
  USART1 (PB6/PB7, the ST-LINK VCP), SPI3 at /8 (10 MHz, ST's; Zephyr uses
  2 MHz) or `-DWIFI_SPI_PRESCALER`, EXTI1 for READY, the SPIRIT1 shut down
  and the SPBTLE-RF held in reset, both deselected. `xWifi` over
  `eswifi::Ism43362` (`ntpIntervalMs` 0: the module gives no time), the
  L432 bring-up's `services.cpp` by path (its `Core/Inc` after this one's,
  so this project's main.h, config.h, log.h and FreeRTOSConfig.h win), echo
  on port 7 to 3 clients. The STM32CubeL4 package's FreeRTOS is 10.3.1, whose
  `cmsis_os2.h` sits in `CMSIS_RTOS_V2/`; ST's newer stm32_mw_freertos
  (10.6.2) wants CMSIS's (`-DCMSIS_RTOS2_INCLUDE_DIR`; itransport's
  `hw/esp32/inc` copy, V2.1.3, works); 11.3.1 wants CMSIS 6's (its cmsis_os2.c
  uses `osThreadPrivileged`). Built with xPack GCC 14 against ST's
  stm32l4xx_hal_driver, cmsis_device_l4 and 10.3.1 or 10.6.2: 38 KB flash,
  58.8 KB RAM (48 KB heap), no warnings but services.cpp's on 10.3.1.
  Not run on the board.

### iNetTransport: TLS client and AWS IoT Core (B-L475E-IOT01A)
The owner's choices (2026-12-07): mbedTLS on the MCU (not the ISM43362's own
TLS), our MqttClient/xMqttClient (not coreMQTT), the thing's certificate and
key in a git-ignored header for now (QSPI flash later). X-CUBE-AWS v3.0.0
(cgriffis46/Claude-AWS-Interface) is for the B-U585I-IOT02A only (TF-M, the
MXCHIP module); nothing of it is used.
- `tls/MbedTlsClient`: one TLS 1.2 client connection, an `iTlsSession`
  (`handshake`, `read`, `write`, `close`, `pending`). Config: `caPem`,
  `serverName` (checked, and sent as SNI), optional `certPem`/`keyPem` (RSA or
  EC P-256), optional `alpn` (nullptr-ended). `begin()` parses once; no
  authority, no name, or a certificate without its key is refused (never a
  connection to whoever answers). `error()`, `verifyFlags()`, `alpn()`.
  Not thread safe: its user serialises it.
- `inet_mbedtls_config.h` now has the client, RSA (PKCS#1 v1.5/v2.1),
  ECDHE-RSA suites and ALPN: AWS's ATS endpoints present RSA certificates under
  Amazon Root CA 1. Still TLS 1.2 only; without `MBEDTLS_HAVE_TIME_DATE` no
  certificate's dates are checked (chain, signatures, name are).
- `xMqttClient::Config::tls`: a handshake on each connection, made before
  `tcpUp_` is set (no other thread touches the connection then), so publishers
  never wait for it. mbedTLS can't read and write one context at once: with
  TLS the MQTT thread waits with `xClient::waitReadable()` (new: sleeps until
  bytes or a close, takes none) outside the session's mutex, then reads under
  it (`tlsRecordMs`, 2 s, for the rest of a record); `pending()` skips the wait
  while decrypted bytes remain. Plain TCP is unchanged.
- `MbedTlsServer::Config::clientCaPem`: mutual TLS (VERIFY_REQUIRED).
- Tests: `MbedTlsClient_test` (14) against `openssl s_server` (its `-cert`
  sends only the leaf: the rest goes in `-cert_chain`), with mbedTLS's heap
  counted: a connection's peak about 31 KB on a 64-bit PC; the key keeps what
  its first uses make (RSA blinding values, 1.8 KB over two connections; EC
  264 B), then each connection gives back all it took. `xMqttTls_test` (56):
  xMqttClient over MbedTlsClient through `SimW5500` to a TLS terminator
  (`MbedTlsServer`, client certificates required) in front of `SimMqttBroker`;
  ThreadSanitizer clean. The terminator must stop sending once its connection
  is gone: the client reconnects on the same simulated socket, and a late send
  lands in the next connection (it did, as alternating decode errors).
  Certificates: `tls/test/make_tls_client_certs.sh` -> `TlsClientCerts.h`.
- STM32_L475_Examples' `b_l475e_iot01a_bringup` builds `b_l475e_iot01a_aws` too with
  `-DMBEDTLS_DIR`: the bring-up's steps, then `Core/Src/aws.cpp` (status to
  `dt/<thing>/status` every 30 s, QoS 1; `cmd/<thing>/#` logged; handshake
  failures explained). `aws_secrets.h` (git-ignored, `.example` beside it),
  `aws_root_ca.h` (Amazon Root CA 1 and 3 from Ubuntu's ca-certificates,
  fingerprints in the header; amazontrust.com unreachable here). The RNG
  (`board_rng_init()`) on CLK48 from PLL Q /4 = 40 MHz (`INET_TLS_HARDWARE_RNG`,
  `hw/stm32/src/TlsStm32Rng.cpp`). mbedTLS's calloc is FreeRTOS's, refusing
  what heap_4's largest free block can't hold (the malloc-failed hook panics).
  Heap 76 KB in the AWS build (`BRINGUP_AWS`; heap_4.c compiled per
  firmware), MQTT thread stack 6 KB (`AWS_MQTT_STACK`; mbedTLS's biggest frame
  ~1.1 KB by `-fstack-usage`, chains not added up). 138 KB flash, 90.9 KB RAM
  (with a throwaway thing; without `aws_secrets.h` and a Wi-Fi network the AWS
  code is gc'd away and the size means nothing). Not run on the board or
  against AWS; the README has the console steps and an IoT policy (general
  knowledge of the policy syntax).
- The ARM build here: xPack GCC 14.2.1-1.1 from GitHub releases; ST's
  stm32l4xx_hal_driver, cmsis_device_l4, stm32_mw_freertos v10.3.1_20230818
  (`-DFREERTOS_DIR=<it>/Source`), CMSIS_5 5.9.0 (`-DSTM32_CMSIS_DIR=<it>/CMSIS/Core`),
  mbedTLS 3.6.2 cloned from GitHub. Host builds share `iNetTransport/lib/`
  (`INET_LIB_DIR`): a sanitizer build overwrites the plain archives, so
  rebuild with `--clean-first` after one.

### iNetTransport: the QSPI flash (B-L475E-IOT01A)
The owner's plan's next step (2026-12-07): the board's Macronix MX25R6435F
(8 MB) on the L475's QUADSPI, with LittleFS, for the web HMI's files and
datalogging.
- `storage/inc/iNorFlash.h`: what `LittleFsNor` needs (size, read, program,
  4 KB erase, powerDown). `SpiNorFlash` and `QspiNorFlash` implement it;
  `LittleFsNor` takes an `iNorFlash&` and no longer includes `SpiNorFlash.h`.
- `storage/inc/iQspiBus.h`: a quad SPI controller. `QspiCommand`
  (instruction, address, alternate bytes, dummies, data lines: 0 none, 1, 2,
  4), `beginCommand`/`beginRead`/`beginWrite`/`beginPoll` (the controller's
  automatic status poll: mask, match, interval), `isBusy()`,
  `lastOpFailed()`, `abort()` (the operation fails), `setFastClock()`.
- `QspiNorFlash` (platform-free, in `inet_spinor`): every wait has a timeout
  and yields through `Config::yield` (and `Config::now` for ms; without a
  clock, looks count). `begin()`:
  1. slow clock, a NOP (wakes deep power-down), a pause of at least 1 ms;
  2. 66h/99h, a pause; 9Fh (read again after a wake if 00/FF);
  3. NoChip unless the capacity byte is 0x11..0x1F; TooBig above 16 MB (no
     4-byte addresses);
  4. RDSR (+RDCR's two bytes on an MX25R, type 0x28): BP cleared, QE set
     (Macronix, `quad`), CR2's L/H bit per `highPerformance`; written only if
     different (WREN, 01h with SR+CR1+CR2, waited, read back: else
     WriteProtected);
  5. the fast clock only in high-performance mode.
  Reads: EBh 1-4-4, mode byte 0xAA (no continuous read), 4 dummies, 4 KB a
  transfer; or 0Bh with 8 dummies on one line. Programs: 38h (or 02h) a page
  at a time. Erase: 20h. Each waits on the poll of WIP (program 50 ms, erase
  400 ms; a timeout aborts the poll: Timeout), then the security register
  (2Bh) for P_FAIL/E_FAIL (Macronix only). A write enable that finds the chip
  busy (WIP, no WEL) waits for it and asks once more. `powerDown()`: B9h after
  waiting ready; the next access wakes it. All from ST's BSP and
  mx25r6435f.h; the 33 MHz limit without L/H is ST's comment; Macronix's
  datasheet wasn't read. 2 KB code (M4F, -Os).
- `hw/stm32/Stm32QspiBus` (+ `Stm32QspiItCallbacks.cpp`, compiled by the
  application, `USE_HAL_QSPI_REGISTER_CALLBACKS` 0): `iQspiBus` on ST's HAL.
  A command without data `HAL_QSPI_Command_IT`; with data `HAL_QSPI_Command`
  (configures only, no wait) then `Receive_IT`/`Transmit_IT`; the poll
  `HAL_QSPI_AutoPolling_IT` (AND, one status byte, automatic stop). Each
  operation sets the handle's timeout (`halTimeoutMs`, 5; HAL_QSPI_Init
  leaves 5 s). A refused call other than HAL_BUSY, or `abort()`:
  `HAL_QSPI_Abort` and, if the handle isn't READY after it, `HAL_QSPI_Init`
  again. A completion with nothing under way is ignored. Two handles at most.
  The clock: `Init.ClockPrescaler` and `HAL_QSPI_Init` (`Prescalers{slow,
  fast}`; ST's 2 and 1 at 80 MHz). Stats: operations, failures, aborts, HAL
  errors, re-inits. 0.9 KB code. The L475's errata (extra FIFO bytes after a
  read) is the HAL's: it aborts after each transfer before the callback.
- `test/sim/SimQspiNor.h`: `SimQspiChip` (an MX25R6435F by command: shapes
  checked, QE needed for 4-line commands, reads above 33 MHz without L/H
  wrong (`tooFast`), busy refuses all but 00/05/2B/66/99, WEL, BP protects
  everything, a locked status register, program/erase times, P_FAIL/E_FAIL,
  deep power-down (35 us wake), 66h-then-99h reset, absent, stuck busy, a
  power cut after N cells (half a program lands)) and `SimQspiBus` (26.7/40
  MHz, refused, failed and hung operations). `QspiNorFlash_test` (59).
- `storage/test/stm32/`: stand-in `stm32l4xx.h` (QUADSPI's struct and its
  158 defines copied verbatim from cmsis_device_l4 V1.7.4's stm32l475xx.h,
  Apache-2.0), DMA and HAL headers, and `SimQuadSpi` (`sim::QuadSpi`): the
  register page is mapped PROT_NONE; each access faults, the handler fills in
  the value, single-steps (TF) and closes the page, so ST's byte accesses to
  DR are seen too (x86-64 Linux only, no sanitizers). Modelled: a command
  starting on its last needed write (CCR without an address, AR with one,
  the first DR byte in indirect write: an inference that makes ST's
  configure-then-switch sequence work), writes ignored while BUSY (ST clears
  AR after an addressless command's CCR; Receive_IT rewrites AR: both
  allowed, anything else counted), the 16 byte FIFO and FTF/TCF/SMF/TEF,
  FLEVEL, the clock held while the FIFO is full or empty, polling, ABORT,
  FSIZE's transfer error, the L475 read erratum (2 bytes, BUSY until an
  abort; made up). RM0351 not read. `QspiNorFlash_hal_test` (with
  `STM32L4_HAL_DIR`): ST's `stm32l4xx_hal_qspi.c` built for the PC as C,
  the handle as ST's BSP sets it, the interrupt run at each yield; data,
  power-down, the erratum, faults (hang, TEF, stuck busy, beyond FSIZE, no
  chip), LittleFS. 20 deliberate breaks caught across both tests.
- The bring-up (STM32_L475_Examples' `b_l475e_iot01a_bringup`, `Core/Src/flash.cpp`):
  QUADSPI as ST's BSP (PE10..PE15 AF10, prescaler 2, FIFO threshold 4, half
  cycle shift, 8 MB, CS high 1 cycle, mode 0; its interrupt at priority 6),
  `QspiNorFlash` yielding with `osDelay(1)` (nothing wakes it from the
  interrupt yet), then with `-DLITTLEFS_DIR` (`BRINGUP_LITTLEFS`) LittleFS on
  the whole chip and `boot.cnt`; before the Wi-Fi; flash stats on the stats
  line. The bring-up thread's stack is 3 KB. `__assert_func` panics with the
  place (LittleFS's asserts; newlib's abort pulled in `_kill`/`_getpid`).
  65 KB flash, 60.3 KB RAM (LittleFS 20.5 KB of code); 44 KB / 59.1 KB
  without LittleFS. Not run on the board.

### iNetTransport: the web HMI on the QSPI flash (B-L475E-IOT01A)
The owner's plan's next step (2026-12-07), in STM32_L475_Examples' `b_l475e_iot01a_bringup`:
- `hmi/bringup.json` (SSD1306 128x64, four screens: board, Wi-Fi, flash, web;
  19 tags). CMake runs iDisplay's `hmi_gen.py` on it; `tools/embed_pages.py`
  (stdlib Python) turns the preview page (37.7 KB) and a gzipped copy (12 KB,
  mtime 0) into `web_pages.cpp` (`kWebPages`, `HttpMemoryFiles::File`).
- `Core/Src/web.cpp`: `web_install_pages()` reads each page back from LittleFS
  (`/www`) and writes only those that differ (`HttpLittleFsFiles::writeFile()`,
  read back again); a page that can't be written is removed (best effort:
  removing needs programs too) and `web_start()` then serves the firmware's
  pages only that run. `WebHmi` (net, tags, flash source injected): `GET /`
  302 to `/hmi.html#live`; `GET /api/tags` passes the raw `names=` value
  (copied out, 384 bytes at most, when other parameters follow; 414 past
  that) to `writeTagsJson()` into a 2 KB buffer on the client's stack
  (`kTagsJsonBytes`; 500 if it doesn't fit: the page asks for all 32 tags at
  once, about 1.1 KB, which the 1 KB buffer refused on the board, 2026-12-08,
  so Live never updated); the rest `HttpStaticFiles` over the flash, then the
  firmware. xHttpServer: 2 clients (`WEB_CLIENTS`, 1 in the board's build), 1 KB requests, 5 KB
  stacks, 3 s idle timeout; daemon 1.5 KB. Plain HTTP, read only (the page's
  Live mode never writes); no uploads (`HttpFileAdmin` needs WebAuth, which
  wants HTTPS).
- `bringup.cpp`: the tags are an `xTagTable` over 32-bit copies the bring-up
  thread refreshes every 500 ms (from `xPortGetFreeHeapSize()`,
  `flash_values()`, the module's stats, `web_stats()`, the echo count), so
  client threads read them without a lock. Echo drops to 1 client with the
  web HMI (`WIFI_ECHO_CLIENTS`); the heap is 64 KB (`BRINGUP_WEB`).
  `flash.cpp`: LittleFS's lock is now an osMutex (`OsLock`), `flash_fs()`.
  `syscalls.c` has `_open` (HttpFiles.cpp's stdio source pulls in fopen).
- CMake `WEB_HMI` (default ON, Python 3 needed; not in the AWS build). 141 KB
  flash, 79.0 KB RAM with LittleFS; 116 KB / 76.0 KB without; 69 KB / 60.3 KB
  with it off (all with a network set: without `wifi_secrets.h` the linker
  drops everything after the module step).
- `BringupWeb_test` (iNetTransport, needs LITTLEFS_DIR and Python 3; 59
  checks with the data log's below; the page's own request, every tag of its
  layout with a desktop browser's headers, included): web.cpp built as the firmware builds it (BRINGUP_LITTLEFS) on
  test/stub + stub_cmsis, the real generated page, LittleFS on `SimQspiChip`,
  `WebHmi` on SocketNetDevice asked by curl, `web_start()` with the chip
  refusing programs, and every tag the JSON reads found in bringup.cpp's table.
  Built with `--gc-sections` (xHmi.cpp is there for `formatNumber()` only).
  10 deliberate breaks caught. Not run on the board.
- `iNetTransport/tools/web_load.py` (stdlib Python; 2026-12-14): N clients
  asking `/api/tags` as the page's Live mode does (every `--interval`, +-20 %,
  a connection a request, 4 s timeout; page reloads, `--burst` connections at
  once), a report line every `--report` s with the board's `web.*`,
  `sys.heap_min` and `wifi.lost`, DOWN after `--down-after` s without an
  answer and BACK; `--csv` logs every request. Written for the board's web
  freeze of 2026-12-09 (a P? reset at 20.4 h, the server not back after it,
  ping still answered by the module). `web_load_selftest` (ctest) runs it on
  a local stand-in that freezes. Not yet run against the board.

### iNetTransport: the data log, sensors and time (B-L475E-IOT01A)
The owner's plan's next step (2026-12-07; their choices: the HTS221 and
LPS22HB, the RTC set from an HTTP Date header, daily CSV files downloaded
over the web), in STM32_L475_Examples' `b_l475e_iot01a_bringup`:
- `storage/inc/iLogStore.h`: append (with a prefix for a new or empty file),
  list a folder, remove, space; `Result` Ok/Busy/NoSpace/Failed.
  `HttpLittleFsFiles` implements it, under its root (so a log under /www is
  served):
  - `appendLog()` opens, writes and closes under the lock, in the upload
    slot.
  - It is all or nothing: LittleFS v2.9 sets `LFS_F_ERRED` on a failed write
    and then commits nothing.
  - Busy while the file is open for reading or held. The allocator doesn't
    protect blocks of read-only open files, so they must never be written.
  - Folders are made with `lfs_mkdir`, keeping its error, so a full file
    system answers NoSpace there too.
- `storage/CsvDayLog` (in `inet_spinor`; storage from `CsvDayLogBuffers<RECORDS,
  COLUMNS, TEXT>`, nothing allocated, one thread):
  - `add(nowMs, utc, values)` (utc 0: unknown); `poll()` writes what is due:
    `flushRecords` (10), the oldest `flushMs` (10 min) old, or
    `requestFlush()`. One append per file, as many lines as the text buffer
    holds.
  - Files `<dir>/YYYYMMDD.csv` (UTC + `dayOffsetS`), or `bNNNNN.csv` (the
    start's number) without a time. The header is
    `utc,boot,uptime_s,<names>` with CRLF. Fields are
    `2026-12-07T12:34:00Z`, the boot, uptime s (64-bit ms inside, so it
    passes 49.7 days); values have fixed decimals, rounded half away from
    zero, with no `-0`. NAN, infinities and |x| x 10^d >= 1e15 are empty.
  - Busy/NoSpace/Failed hold off `retryMs` (5 s); a full queue drops the
    newest (counted).
  - Free space is looked at at start, every `spaceCheckMs` (1 h: `lfs_fs_size`
    walks the file system), after NoSpace, and `retryMs` after removing.
  - Under `minFreeBytes` the oldest go, at most `maxDeletes` a check: other
    starts' undated files (the start furthest back, mod 65536) first, then
    days. Never the pending file, the last written, this start's undated
    file, or names not the log's.
- `http/HttpDate` (namespace `httpdate`): `parse()` reads IMF-fixdate, RFC
  850 (2-digit years: 00-69 20xx) and asctime, case-insensitive, trimmed,
  weekday not checked, :60 taken as :59, 1970..2106-02-07 06:28:15.
  `format()` writes IMF-fixdate. Hinnant's `daysFromCivil`/`civilFromDays`,
  `weekday()`. From RFC 9110 section 5.6.7 (general knowledge, not re-read
  here). GCC defines `unix` as a macro in gnu modes: never name a variable
  that.
- The bring-up:
  - `clock.cpp`: the RTC on the LSE (LSI fallback; prescalers 127/255 or
    127/249). Backup register DR0 holds 0x7C10C5E7 once set from a server.
    A thread (2 KB) GETs `TIME_URL` with `xHttpClient` (keep-alive off: four
    sockets), takes the `Date` header, refuses anything before
    `TIME_MIN_UTC` (2026), writes the RTC under a mutex and logs the step.
    At once, then every 6 h (every minute until the first).
  - `sensors.cpp`: I2C2 (PB10/PB11 AF4, timing 0x00702681, ST's BSP), a
    CMSIS mutex, and plain `hts221` (1 Hz) and `lps35hw` (one-shot, a
    second) on `Stm32HalI2CTransport` in one thread (1 KB) every 10 ms.
    Stale after 5 s.
  - `datalog.cpp`: `CsvDayLogBuffers<32, 6>` on `flash_files()` (flash.cpp's
    one `HttpLittleFsFiles` on /www, shared with the web server), `/log`, a
    record every `LOG_PERIOD_MS` (60 s; t_c, rh_pct, p_hpa, lps_t_c, heap,
    rssi), polled from the bring-up thread. Built when LittleFS and the web
    HMI are both on (`BRINGUP_LOG`).
  - `web.cpp`: `WebConfig::logs`/`logDir`. `GET /logs` (HTML) and
    `/api/logs` (`{"dir","files":[{"name","size"}],"more"}`), newest first:
    days, then undated by start. Only CsvDayLog's names, so nothing needs
    escaping. At most `kMaxListed` (40); the rest are counted. No log routes
    when the flash's pages aren't served. `web_start()` takes the
    `HttpLittleFsFiles*`.
  - `resetlog.cpp` (`ResetLog`, 2026-12-08): each ISM43362 reset's report
    (its time, the commands answered before it, the reset line; what the
    console logs as `[wifi]   before:`/`reset:`) appended to
    `/log/wifiNNNN.txt` (0001..9999, 32 KB each, the newest two kept; at
    start the highest number is taken up again with its size). The Wi-Fi
    thread builds it in a 1 KB buffer (begin/line/end), the bring-up thread
    writes it with `appendLog()`: one waits at a time, a second is dropped
    and counted; Busy (a download) retried, Failed/NoSpace dropped and
    counted. Listed by `/logs` and `/api/logs` after the CSV files ("Wi-Fi
    resets N"); the stats line names the file. Bodies only for P commands,
    as the console's lines, so never C?'s passphrase. 1 KB of SRAM1.
  - `flash.cpp` no longer walks the file system each stats line:
    `flash_note_free()` takes the log's figure.
  - `log_num()` formats floats (newlib-nano's printf has no `%f`).
  - The heap is 68 KB (web), 80 KB (AWS), 52 KB (neither).
  - Sizes: 176 KB of flash and 90.2 KB of RAM; the AWS build 94.4 KB of RAM.
- `lps35hw` is the LPS22HB's driver too (same registers; WHO_AM_I 0xB1):
  `lps22hb_ref_test` (`-DLPS22HB_REF_DIR=<ST's lps22hb-pid>`, 11 checks, 4
  breaks caught) runs ST's driver against the same simulated chip.
- Tests:
  - `HttpDate_test`.
  - `CsvDayLog_test`: in RAM (`MemStore`), and on LittleFS on `SimQspiChip`.
    The LittleFS part covers 40 days in a 64-block partition, a full file
    system, and power cuts at each of an append's flash operations (old or
    new, never partial).
  - `BringupWeb_test` (now 57; 78 with the reset reports, 3 deliberate
    breaks caught).
  - 20 deliberate breaks caught.
- Not run on the board.

### iNetTransport: blob stores and the SPI FRAM (for retained PLC tags)
Added 2026-12-07 for PLCTransport's retained tags (`PlcRetainSaver`); the
owner's choice: an SPI FRAM, keeping LittleFS too.
- `storage/inc/iBlobStore.h`: one blob, `load` (Ok/Missing/Failed), `save`
  (all or nothing), `erase`.
  - `LittleFsBlob` (below, from the console work) implements it
    (2026-12-08, the owner's choice over a second LittleFS class of the
    same shape). Inline limit: LittleFS's `inline_max` is the smaller of
    the cache (256), `attr_max` (1022) and block/8 (512), so a file up to
    256 bytes, 244 of data after LittleFsBlob's 12-byte header, lives in
    its folder's metadata (read in lfs.c v2.9.3).
  - `NvRamBlobStore` (`inet_spinor`) on an `iNvRam`: two slots of
    `slotBytes`, a 16-byte header each (NVB1, sequence, length, CRC-32C).
    A save goes to the older slot, blob first and header last, then reads
    it back. Load takes the newest valid slot (`fellBack()` if it had to
    use the older one); Missing if neither has the magic, Failed if
    neither is valid.
  - Why CRC-32C and not CRC-32: PLCTransport's blob ends with its own
    CRC-32, and a CRC-32 over data that ends with its own CRC-32 is the
    same constant for every blob of that length. A header written before
    its blob would then have passed. Found by a deliberate break; a test
    keeps it. (LittleFsBlob's CRC-32 has the same blind spot for such a
    blob; harmless there, as LittleFS commits the file whole.)
- `iNvRam` (size, read, write) and `SpiFram`: MB85RS / FM25V command set
  (WREN, RDSR, WRSR, READ, WRITE, RDID; 2-byte addresses up to 64 KB, 3
  above), the size from RDID (Adafruit_FRAM_SPI's table; Cypress parts
  after their 0x7F continuation codes) or `Config::sizeBytes`. `begin()`
  clears BP1/BP0/WPEN. Each write: WREN, WEL checked, WRITE. Every wait
  bounded (`busTimeoutMs`, 200). `test/sim/SimSpiFram.h` simulates it
  (WEL, block protection, WP, faults, a power cut after N bytes).
- Wear on the QSPI flash (`BlobStore_test`, LittleFsBlob on `SimQspiChip`):
  a 200-byte blob is stored inline, 0.143 erases a save, the metadata pair
  moving every `block_cycles` (500); a 600-byte one costs 1.036 erases a
  save. Spread over the partition, 100k cycles is 454 or 63 years at a save
  every 10 s, 45 or 6 years at one a second. The MX25R's 100k cycles is
  general knowledge.
- The bring-up: wired once (`-DPLC_RETAIN`, LittleFS or an FRAM on SPI1:
  D13 PA5 SCK, D12 PA6 MISO, D11 PA7 MOSI, D10 PA2 CS, AF5), then taken
  out on 2026-12-08 at the owner's word to keep RAM free: with the console
  the bring-up is at 97.7% of its 96 KB, and retained tags took about
  1.1 KB more (98.8%). It is in this branch's history (commit "iBlobStore,
  SpiFram and retained PLC tags in the L475 bring-up"): `retain.cpp`, the
  SPI1 board code, and `cxx_support.cpp` (`operator new` on FreeRTOS's
  heap, `abort()` as a panic to keep newlib's `_kill`/`_getpid` out).
- Tests: `BlobStore_test` (71 checks: both stores through the interface,
  SpiFram against the simulator, a power cut at each of 322 points of FRAM
  saves, the wear figures). 22 deliberate breaks caught.
- Not run on a board; no FRAM has been attached; FRAM datasheets not
  read (the commands and IDs are Adafruit's).

### iNetTransport: Wi-Fi scan, stores and the console (B-L475E-IOT01A)
Phase 4 of the terminal login (the owner's, 2026-12-07; not safety grade, so
safeTransport isn't run against it):
- `iWifiDevice::scan()` (`WifiNetwork`: SSID, BSSID, RSSI, channel,
  `WifiSecurity`), answered through `iNetDeviceHost::scanned()`;
  `xWifi::scan(out, max, timeoutMs)` with a request id, so a late answer
  isn't taken by the next scan. `xWifi::startAccessPoint(ssid, pass, channel,
  timeoutMs)` the same way (2026-12-08; waits for the link, a refusal answered
  at once; `accessPoint()`; xWifi wipes its passphrase copy once the device
  has it). `eswifi::Ism43362` as ST's
  `ES_WIFI_ListAccessPoints`: `F0=2` then `MR` a network at a time on firmware
  3.5.2.5 and later, `F0` in one answer before; each line's fields after the
  SSID from its end; hidden networks dropped; strongest first. Answer text and
  WPA3's name inferred from ST's code. `Ism43362_test` 259, `Ism43362Ref_test`
  48.
- `storage/LittleFsBlob`: a small file saved whole (12 byte header "BLOB",
  length, zlib CRC-32; `<path>.new` then `lfs_rename`, atomic), `load()`
  Missing only with no file, the file buffer wiped after each call.
  `LittleFsUserStore.h` (`/etc/users`, iAuth's `iUserStore`) and
  `inc/WifiSettings.h` ("WIFI" v1: flags, SSID, passphrase; WPA2's rule: 8..63
  printable, 64 hex, or empty for open). The passphrase is stored in the
  clear (the module needs it). `LittleFsBlob_test` (75, power cuts).
- iDisplay `terminal/inc/iWifiSetup.h` and `xShell::setWifi()`: admin-only
  `wifi`, `wifi scan`, `wifi join [n]`, `wifi forget`, `wifi ap` (the
  application's `iWifiSetup::startAccessPoint()`, which hands back the name
  and password shown; the status line says "access point"), `wifi setup` (a VT100
  screen in the shell's own thread: xScreen gets only arrow keys, the screen
  needs typing; a lone Esc after 50 ms, status every 2 s, scan timeout 20 s),
  `wifi trace [n]` (`iWifiSetup::trace()`, false by default; 200 lines, 0
  stops, 5000 at most; the bring-up logs the socket commands' answers and
  keeps them in its reset log's file). `shell_auth_test` 199.
- The bring-up (STM32_L475_Examples' `b_l475e_iot01a_bringup`, `TERMINAL_SHELL`, on with
  LittleFS and WEB_HMI): `console.cpp` (`xShell` on USART1, interrupt-driven
  now; users from `/etc/users`, the first admin at the terminal; salts from
  the RNG; once it runs `log_printf()` goes to an `xLogLines` ring of 32,
  `log [n]`), `wifisetup.cpp` (`BringupWifi`, the `iWifiSetup`: its own
  thread, 2.5 KB, since `xWifi`'s join and scan block; `/etc/wifi`, else
  `WIFI_SSID` while nothing is stored; also in the AWS build with LittleFS).
  Services and web start once the link first has an address (`netStart()`
  from the bring-up loop). The console's storage is in SRAM2 (`.ram2_noload`,
  NOLOAD: built with placement new after zeroing; the script's `.sram2*`
  wildcard would have caught a `.sram2_bss` name and loaded it from ROM).
  Heap 72 KB with the console. 208 KB flash, 93.8 KB RAM + 9.3 KB SRAM2; 177
  KB / 89.7 KB without the console. Not run on the board or in PuTTY.
- First run on the board (the owner's, 2026-12-08): the clock, the QSPI flash
  (ID C22817, quad, high performance at 40 MHz), LittleFS (formatted, mounted
  in 93 ms), the console (the first admin made at the terminal), the HTS221 and
  LPS22HB and heap_5 in both regions (50.7 KB free before the network) worked.
  The ISM43362's scan answered without error and found no networks, and about
  one command in twenty was answered ERROR: `eswifi::Param::answerTap` and the
  bring-up's `[wifi] scan`/`[wifi] ERROR` log lines were added to see why. With
  the console the stats lines come every minute (they had filled `log`).
  The SSID typed in `wifi setup` joined (RSSI about -50), and the time came
  from the HTTP Date header, but the address shown was DNS1 (1.1.1.1): the real
  module's `C?` has more fields after DNS2 than ST's code reads, so the driver
  now finds `C0`'s address among them (seen right on the board afterwards:
  192.168.4.156). The web HMI page was served from the board and shown in a
  browser. The module's scan answers turned out to be `[SOMA]#001,...[EOMA]`,
  each MR answer after the first starting with a line feed and "\r\n" before
  its network, one answer of only that before OK (firmware not logged yet);
  the driver reads every line of an answer now: `wifi scan` on the board then
  listed 13 named networks, strongest first, with RSSI, channel and security.
  `f` (forget) in `wifi setup` then froze the console: the lost link failed
  every socket and `xHttpServer`'s accept loop spun on the ended listen,
  starving the BelowNormal threads. Fixed (an ended listen pauses 200 ms and
  listens again; `xClient::closed()`); not yet re-run on the board. A thread
  that waits on a socket must not loop on a call that returns at once once
  the interface has closed it.
- SRAM2 for the rest (2026-12-08, the owner's choice of two of the ways
  offered to free SRAM1; removing PLCTransport wasn't one, since the bring-up
  never used it):
  - `RAM2_BSS` (`Core/Inc/ram2.h`) puts the large fixed objects in
    `.ram2_bss`, after `.ram2_noload`: the Wi-Fi chip, its bus and `xWifi`,
    LittleFS, the file store, the data log, the web server, the time client
    and `g_setup`, 12.8 KB.
  - The FreeRTOS heap is heap_5 (`Core/Src/memory.cpp`), in two regions:
    what SRAM2 has left (the linker script's `._ram2_heap`, at least
    `BRINGUP_HEAP_SRAM2`, 8 KB, checked by an ASSERT against a symbol
    memory.cpp defines in assembler), then `configTOTAL_HEAP_SIZE - 8 KB`
    in SRAM1.
  - Both are set up from `.preinit_array`: after the startup code zeroes
    `.bss`, before any constructor and so before any allocation.
  - SRAM1 with the console: 73.0 KB of 96 (was 93.8). The heap is 64 + 9.9
    KB (was 72). Without the console: 68.9 KB of SRAM1. The AWS build, with
    a throwaway thing: 83.9 KB of SRAM1 (was 94.4), heap 72 + 24.8 KB.
  - Nothing in SRAM2 is a DMA buffer, and nothing should be: whether DMA
    reaches 0x10000000 wasn't checked.
  - Not run on the board. BringupWeb_test passes (web.cpp has the marker;
    it's empty off ARM).

## Debugging on hardware

The owner captures with a Saleae logic analyser and sends the CSV
exports; `tools/saleae/saleae_log.py` turns them into a timeline.

- `itransport/inc/DebugLog.h`: text lines `<seq> <ms> <tag> <what>
  [<value>...]` on any `iTransport` UART, and debug pins through the
  port. A log call formats on the stack (no printf), copies into a ring
  (`ITRANSPORT_DEBUG_RING`, 1 KB) under the port's lock and returns, so
  interrupts may log; `dbg::poll()` (idle loop or a low priority task)
  hands the ring to the UART, two 128 byte buffers in turn. A full ring
  drops lines and counts them; the seq gap shows it.
- `ITRANSPORT_DEBUG` (CMake cache variable, PUBLIC on sensor_transport):
  0 off (every macro empty, arguments not evaluated), 1 faults
  (`DBG_FAULT`, `DBG_PIN`/`DBG_PULSE`), 2 + events (`DBG_EVENT`: state
  changes, configuration), 3 + per-transfer trace (`DBG_TRACE`). Define
  it the same in the libraries and the application (in CubeIDE, the
  iTransport library project and the application): the bus hooks (and
  safeTransport's `DualChannelLink`) depend on it. `dbg::begin()` pulls in about
  1.3 KB of RAM even at 0; guard it with `#if ITRANSPORT_DEBUG`.
- Hooks so far: `SensorStateMachine` (every driver: `st <from> <to>`,
  `fail`, `bus-err`, `issue-timeout`, `land-timeout`; tag "ssm" until
  `setDebugTag()`), `BusTransport` ("bus": start/done/mutex-busy/in-use/
  not-issued at 3, xfer-fail/irq-idle/irq-unknown/no-slot), ublox_gps
  and mtk3339 (cfg-send/ack/nak/reject/noanswer/done, module-start,
  antenna, rx-overflow, silent; every sentence at 3) (and
  safeTransport's `DualChannelLink`, "dcl"). `tools/saleae/saleae_log.py --faults` knows
  the fault names; add new ones there.
- Pins (`dbg::DbgPin`): 0 pulsed in the bus completion interrupt, 1 high
  while a bus transfer is in flight (one pin for every bus), 2 pulsed
  on a state change, 3 pulsed on a fault; 4 and up the application's.
- STM32: `hw/stm32/inc/Stm32DebugPort.h` (HAL_GetTick, PRIMASK lock,
  BSRR pins). On the Nucleo-L432KC, USART2 TX is PA2, which is also the
  ST-LINK virtual COM port (from the Nucleo-32 manual, not checked
  here): log there at 921600 8N1 and clip the analyser on PA2. Pins:
  any four free GPIOs, push-pull, very high speed, chosen in CubeMX.
  Sample at 10x the baud rate or more (general knowledge).
- Saleae: Async Serial analyser on the TX channel (921600, 8 bits, no
  parity, 1 stop, LSB first), display radix hex, export the table as
  CSV; export the digital channels as CSV for the pins; then
  `python3 tools/saleae/saleae_log.py --serial s.csv --digital d.csv
  --pins "0=bus-irq,1=transfer,2=state,3=fault"`. The CSV formats it
  reads are from memory of Saleae's documentation: check them against
  the first real export.
- The owner's analyser has 4 channels and its exports step in 100 ns
  (10 MS/s): SPI needs 2.5 MHz or less to decode (at 10 MHz each bit is one
  sample). For SPI clip CS, SCK, MOSI and MISO; there is no room for IRQ.
  WiFi101 sets its SPI clock in `nm_bus_wrapper_samd21.cpp`'s `SPISettings`
  (12 MHz; an 8 MHz 32u4 makes 4 MHz of it, which still decoded). On the
  NUCLEO-L432KC, SB16 and SB18 join A4/A5 (SCK/MISO) to D4/D5: anything on
  D5, such as the sensor bring-up's 921600 debug UART, shows up on MISO.
- `saleae_log.py --rtc-edge --i2c i.csv --digital d.csv --sqw 0 --pps 3`:
  which SQW edge an RTC's seconds tick on (from fast reads of register 0,
  each taken at its last START), and the SQW against the PPS.
- `dbg::setTap(fn, ctx)`: the log's text also handed to fn as poll()
  takes it (128 byte pieces, not cut at line ends), with or without a
  UART (`begin(nullptr, port)`): iDisplay's `xLogLines` shows it.
- Tests: `itransport/test/debug_log_test.cpp` (level 3, with
  `debug_log_off.cpp` at 0) and `tools/saleae/test_saleae_log.py`
  (made-up exports).

## How a sensor driver is written

Follow an existing driver (`lps35hw` for registers, `HMC6352` for
command-style chips, `mmc56x3`/`lsm303dlhc` for the newest):

- `template <typename TTransport> class foo : public SensorStateMachine<TTransport, foo_state_t>`.
  The driver *inherits* its transport; everything after `param` in the
  constructor goes to the transport's constructor:
  `xfoo<Stm32HalI2CTransport> s(param, &hi2c1, FOO_ADDR, i2c1Mutex);`
- `static_assert` that `TTransport` derives from `ISensorTransport`
  (or whichever interface it needs).
- `main(nowMs)` is a `switch` over states. Every bus access is two
  states: one that issues it (`issued(this->readRegs(...), wait_state, nowMs)`)
  and one that waits (`if (landed(nowMs)) {...}`). Never block or spin.
- Buffers the transport fills must be members, not locals.
- Write-only chip registers: build the value each time; never read
  back and modify.
- Timeouts: `issued`/`landed` carry the bus timeout; long polls use a
  `phase_start` timeout and `fail()`. The error state waits for
  `errorCleared(nowMs, backoff)`, then restarts from init.
- `onFail()` sets readings to NAN. Readings are NAN until the first
  one. `newData()` and getters clear the flag.
- The done state sleeps at most `request_poll_ms` (100 ms) at a time so
  `startMeasurement()` is seen promptly; `sleep()` is a no-op stub,
  overridden by the `x*` FreeRTOS variant with `osDelay()`.
- Files: `inc/foo.h` (class), `src/foo.tpp` (member definitions,
  included at the end of the header by relative path `../src/foo.tpp`,
  and including `../inc/foo.h`), `inc/xfoo.h` (RTOS variant),
  `test/foo_test.cpp` + `test/stub/cmsis_os2.h`, `CMakeLists.txt`
  defining `foo_sensor` (INTERFACE) and the test. Add the folder to the
  `foreach` list in `isensor/CMakeLists.txt`.
- Tests simulate the chip (`MockChip`) behind a bare `ISensorTransport`
  (`MockBus`) and behind the real `I2CTransport` with the HAL calls
  faked (`LoopI2C`); cover absent/wrong chips, stuck and refused
  transfers, stalled measurements, tick rollover, and the `x*` sleep
  times.
- A period runs start to start: move it on with `nextPeriod(_lastStart,
  nowMs, period)`, not `_lastStart = nowMs` (which adds each late wake-up).
- Code must build as C++14 (`-std=gnu++14 -fno-exceptions -fno-rtti`),
  which is what STM32CubeIDE uses, even though CMake asks for C++17.

## Building and testing

Every module builds on its own on a PC. Use these flags for host tests:

```
cmake -S <isensor|iTransport|iNetTransport> -B build \
      -DSENSOR_FW_HARDWARE=HOST -DITRANSPORT_BUILD_WIRINGPI=OFF -DSENSOR_FW_BUILD_TESTS=ON
cmake --build build && ctest --test-dir build
cmake -S iDisplay -B build -DSENSOR_FW_HARDWARE=HOST \
      -DITRANSPORT_BUILD_WIRINGPI=OFF -DSENSOR_FW_BUILD_TESTS=ON   # ssd1306_test, gui_test
cmake -S iRadio -B build -DSENSOR_FW_HARDWARE=HOST \
      -DITRANSPORT_BUILD_WIRINGPI=OFF -DSENSOR_FW_BUILD_TESTS=ON   # davis, rfm95, sx126x, aes_cmac, lorawan, meshcore tests
cmake -S iCan -B build -DSENSOR_FW_HARDWARE=HOST \
      -DITRANSPORT_BUILD_WIRINGPI=OFF -DSENSOR_FW_BUILD_TESTS=ON   # mcp2515_test (+ mcp2515_ref_test, bxcan_test, bxcan_defs_test with their dirs)
cmake -S iAuth -B build -DSENSOR_FW_BUILD_TESTS=ON                 # auth_test
cmake -S iMicroPython -B build -DSENSOR_FW_BUILD_TESTS=ON \
      [-DLITTLEFS_DIR=<littlefs v2.9.3>]                          # upy_test, upy_thread_test (+ upy_lfs_test)
cmake -S iWeather -B build -DSENSOR_FW_BUILD_TESTS=ON \
      [-DLITTLEFS_DIR=<littlefs v2.9.3>]                          # rain and wind tests (wind uses itransport's headers)
cmake -S iVision -B build -DSENSOR_FW_BUILD_TESTS=ON \
      -DZXING_DIR=<zxing-cpp v2.3.0> -DMBEDTLS_DIR=<mbedtls 3.6> \
      [-DLIBCAMERA_VIRTUAL_DATA=<libcamera>/share/libcamera]        # vision_core_test, zxing_decoder_test, barcode_node_mqtt_test (+ libcamera_virtual_test)
```

Last known results: iVision 8 and iMicroPython 4 with LITTLEFS_DIR
(2026-12-19: vision_script_test 47, barcode_node_script_test 11,
barcode_node_mqtt_test 35, vision_core_test 158; upy_test 122 and re_check
new; iMicroPython also under ASan/UBSan). Last known results: iVision 6 (2026-12-19: decode_bench_host_324 and
_324_fast new, vision_core_test 154; also under ASan/UBSan and for aarch64
under qemu; the Coral bench's QEMU check agrees on 113 lines with GCC
10.3.1). Last known results: iVision 4 (2026-12-17, new: vision_core_test 110,
zxing_decoder_test 96, libcamera_virtual_test 19, barcode_node_mqtt_test 30;
the MQTT test also with the node under ASan/UBSan and for aarch64 under
qemu). mosquitto and openssl are needed for the MQTT test.

Last known results: iTransport 19 (2026-12-17: i2c_block_transport_test new)
and isensor 54 with VL53L8CX_REF_DIR and VL53L7CX_REF_DIR (vl53l7cx_test,
vl53l7cx_ref_test and vl53l7cx_ref4_test new; no other optional dirs), at
ITRANSPORT_DEBUG 0 and 3. Last known results: iTransport 18 and iNetTransport 52 (2026-12-14:
linux_rtos_test and linux_rtos_tsan_test new, and iNetTransport's four
`*_linux` tests; no optional dirs; the `*_linux` tests and linux_rtos_test
also for aarch64 under qemu). Last known results: iDisplay 30 (2026-12-13: prog_upload_test new, with
MPY_CROSS; shell_auth_test 190), iMicroPython 3 with LITTLEFS_DIR (upy_test,
upy_thread_test, upy_lfs_test; ASan/UBSan and TSan). iNetTransport 58 with MBEDTLS_DIR, LITTLEFS_DIR,
STM32L4_HAL_DIR, ISM43362_REF_DIR and L475_EXAMPLES_DIR, at levels 0 and 3
(2026-12-08: the ISM43362's access point and UDP responder; Tls_test failed
2 runs in 11 at level 0, in its DeviceCert part, also run alone: not
chased here). iNetTransport 56 with MBEDTLS_DIR, LITTLEFS_DIR and
STM32L4_HAL_DIR, 46 with ISM43362_REF_DIR (2026-12-08: LittleFsBlob_test new;
Tls_test failed once run in parallel with the other socket tests, passed in
sequence), iDisplay 29 at levels 0 and 3 (shell_auth_test now 139). iNetTransport 55 with MBEDTLS_DIR, LITTLEFS_DIR and
STM32L4_HAL_DIR (2026-12-07: WebAuthTable_test new), iDisplay 29 at levels 0
and 3, iAuth 1, PLCTransport 9 and safeTransport 27 (with PLCTransport and
LITTLEFS_DIR) against it. iDisplay 29 (2026-12-07, levels 0 and 3: shell_auth_test
and iAuth's auth_test new), iAuth 1. iNetTransport 53 with MBEDTLS_DIR, LITTLEFS_DIR and
STM32L4_HAL_DIR (2026-12-07: HttpDate_test and CsvDayLog_test new), isensor
47 with LPS22HB_REF_DIR (lps22hb_ref_test new), PLCTransport 9 against it. iNetTransport 51 with MBEDTLS_DIR, LITTLEFS_DIR and
STM32L4_HAL_DIR (2026-12-07: BringupWeb_test new). iNetTransport 50 with
the same (2026-12-07: QspiNorFlash_test and QspiNorFlash_hal_test new),
iWeather 6 with LITTLEFS_DIR and PLCTransport 9 against it (after
LittleFsNor's change). iNetTransport 47 with MBEDTLS_DIR and no other dirs
(2026-12-07: MbedTlsClient_test and xMqttTls_test new; 46 at ITRANSPORT_DEBUG
3), PLCTransport 9 against it. iNetTransport 43 with ISM43362_REF_DIR and no other
dirs (2026-12-06, Stm32EsWifiSpiBus_test new; Ism43362_test and
Ism43362Ref_test new before it). isensor 47 with HTS221_REF_DIR (2026-12-06, hts221_test and
hts221_ref_test new; hts221's at levels 0 and 3). iRadio 34 (2026-12-06, levels 0 and 3, with
SPIRIT1_REF_DIR: spirit1_ref_test; davis_iss_test, spirit1_test and
davis_iss_e2e_test new, itransport's tests now 16 of them). iWeather 5 (rain_core_test, rain_log_test,
rain_accumulator_test, wind_test, xrain_logger_test; 6 with LITTLEFS_DIR:
rain_log_lfs_test, not given on 2026-11-03), iTransport 16 with
modbus_rtu_master_test, isensor 42 (2026-11-03, level 0). isensor 44 with
vl53l0x_test and vl53l1x_test, 46 with VL53L1X_REF_DIR, VL53L4CD_REF_DIR and
VL53L0X_REF_DIR (2026-11-06, levels 0 and 3); 45 with vl53l8cx_test, 49 with
VL53L8CX_REF_DIR too (vl53l8cx_ref_test, vl53l8cx_ref4_test). isensor 40 tests (its drivers, ds18b20_esp32_test,
analog_probe_test, nmea_parser_test and sea_level_barometer_test, plus
itransport's 14; 44 with BME68X_DIR and BMP3_DIR, not re-run since the new
ones), iTransport 14 (with esp32_onewire_test and esp32_adc_test; 15 with
FREERTOS_KERNEL_DIR: esp32_cmsis_os2_test), iNetTransport 48 with MBEDTLS_DIR, LWIP_DIR, LITTLEFS_DIR, FATFS_DIR and
WINC_REF_DIR (2026-11-06, with BringupServices_test; at ITRANSPORT_DEBUG 0 and 3),
iDisplay 25 (ssd1306_test,
hd44780_test, gui_test, hmi_test, hmi_gen_test, hmi_render_test, cell_test,
terminal_test, shell_test, tag_json_test, tag_json_page_test and
itransport's 14; 2026-10-26), iRadio 26 (davis_test,
davis_rfm69_test, xdavis_rfm69_test, davis_sx1276_test,
xdavis_sx1276_test, aes_cmac_test, rfm95_test,
lorawan_frame_test, lorawan_mac_test, meshcore_crypto_test,
meshcore_packet_test, meshcore_node_test, sx126x_test, sx126x_pico_test
and itransport's 12), iCan 13 (mcp2515_test and itransport's 12; 16 with
MCP2515_REF_DIR, STM32L4_HAL_DIR and STM32L4_CMSIS_DEVICE_DIR:
mcp2515_ref_test, bxcan_test, bxcan_defs_test), all passing,
at ITRANSPORT_DEBUG 0 and 3 (2026-10-26, with main's davis_sx1276 merged
in; iTransport, isensor and iDisplay re-run at 0 since the ESP32 1-Wire, ADC,
XGZP6857D, probes and tag JSON; iNetTransport, iRadio and iCan not, and
count itransport's 12 then; on 2026-10-25 iNetTransport's xMqtt_test failed once at level 3 and
passed every rerun). `python3 tools/saleae/test_saleae_log.py`: 9. Each test file also
has a one-line `g++` build command in its header.

`SENSOR_FW_HARDWARE` is `STM32` (default; needs `CMSIS_RTOS_INCLUDE_DIR`,
`STM32_HAL_INCLUDE_DIR`, `STM32_PROJECT_INCLUDE_DIR`), `ARDUINO`
(`ARDUINO_CORE_INCLUDE_DIR`), `RP2040` (from a Pico SDK project, after
`pico_sdk_init()`; builds `PicoTransportLibrary`) or `HOST`. `isensor` and `iNetTransport`
(and safeTransport, from its own repository) find itransport through `ITRANSPORT_DIR` (default
`../iTransport/itransport`).

For ARM checks, an xPack `arm-none-eabi-gcc` can be downloaded from
GitHub releases; compile with the CubeIDE flags above plus
`-mcpu=cortex-m4 -mfpu=fpv4-sp-d16 -mfloat-abi=hard -mthumb`.

For RP2040 checks, clone the Pico SDK (`git clone --depth 1 --branch
2.1.1 https://github.com/raspberrypi/pico-sdk`; no submodules needed)
and build a small project that includes `pico_sdk_import.cmake`, calls
`pico_sdk_init()`, sets `SENSOR_FW_HARDWARE=RP2040` and
`ITRANSPORT_BUILD_WIRINGPI=OFF`, adds `isensor/` (which adds
itransport), and links `PicoTransportLibrary` and the sensor targets:
configure with `-DPICO_SDK_PATH=... -DPICO_BOARD=pico
-DPICO_PLATFORM=rp2040` and the xPack toolchain on `PATH`. For the
RP2350: `-DPICO_BOARD=pico2 -DPICO_PLATFORM=rp2350-arm-s`, or
`-DPICO_PLATFORM=rp2350-riscv -DPICO_GCC_TRIPLE=riscv-none-elf` with the
xPack `riscv-none-elf-gcc` 14 on `PATH`. RP2350 builds fetch and build
picotool from source the first time (`PICOTOOL_FETCH_FROM_GIT_PATH`
keeps it for reuse).

## Related repository: cgriffis46/STM32_Static_Lib_Src

STM32CubeIDE static library projects for the STM32F407VG (F4) and
STM32L432KC (L4).

- `STM32{F4,L4}xx_iTransport_Static_Lib` builds itransport and the STM32
  HAL transports. It carries the HAL and `cmsis_os2.h` headers only, no
  HAL sources. `Callbacks/` holds the interrupt callbacks for the
  application to compile itself. `LibConfig/main.h` stands in for the
  application's `main.h` and must not go on an application's include
  path.
- `STM32{F4,L4}xx_iSensor_Static_Lib` carries isensor and all the
  drivers as headers. The `.a` only holds `SensorBase`, `BMP280Sensor`
  and `xBMP280`.
- `STM32L432KC_MMC56x3_Static_Lib` and `STM32L4xx_lsm303dlhc_static_lib`
  compile the new drivers for `Stm32HalI2CTransport`, bare metal and
  `x*` (`mmc56x3_stm32.h`, `lsm303dlhc_stm32.h`, which declare them
  `extern template`). Their workspace project names are
  `stm32L4xx_MMC56x3_static_lib` and `stm32l4xx_lsm303dlhc_static_lib`.
  Their old blocking classes were removed.
- The older PM25, SHT31, HTU21DF, xPM25, RTC and SCD30 libraries are
  untouched.
- **Updating:** this repo is the source of truth. Run
  `sh sync_from_claude_itransport.sh /path/to/Claude-iTransport` from
  that repo's root (update its `SENSORS` list when adding a driver);
  `SOURCE.txt` records the commit.
- **HAL rule:** `USE_HAL_{I2C,SPI,UART}_REGISTER_CALLBACKS` must be 0 in
  both the libraries and the application. The callbacks need the weak
  HAL ones, and the setting changes the HAL handle layout. The old
  xPM25 library needs UART = 1, so it can't share an application with
  these.
- Link order in an application: MMC56x3/LSM303DLHC library, then
  iSensor, then iTransport. The repo's README.md has the full setup.

## Related repository: cgriffis46/STM32_L475_Examples

The B-L475E-IOT01A's firmware moved there on 2026-12-08 (the owner's choice:
the bring-up had grown past an example of iNetTransport): `b_l475e_iot01a_bringup`
(FreeRTOS: Wi-Fi, QSPI flash and LittleFS, sensors, web HMI, data log,
console), `b_l475e_iot01a_st_trace` (ST's WiFi_HTTP_Server traced) and
`l475_davis_iss` (the bare-metal simulated Davis ISS). The notes on them above
stay here as their record up to the move; new ones go in that repository's
CLAUDE.md. It vendors this repository's modules into `lib/Claude-iTransport`
with `sync_from_claude_itransport.sh` (only tracked files, no tests or
examples, plus the L432 bring-up's `services.cpp`/`services.h`, which the L475
bring-up serves echo with; `SOURCE.txt` records the commit) and LittleFS
v2.9.3 into `lib/littlefs`. `BringupWeb_test` stays here and builds the
bring-up's `web.cpp` and `resetlog.cpp` from a checkout of it next to this one
(`../STM32_L475_Examples`) or `-DL475_EXAMPLES_DIR`; without one it is skipped.
Changing `services.cpp`, the HTTP, storage or ISM43362 code: build that
repository after syncing.

## Related repositories: the example projects

cgriffis46/STM32-xSensor-Library (STM32CubeIDE projects: the NUCLEO-L432KC
sensor bring-up, the GPS clocks, the L476RG CAN example) and
cgriffis46/ESP32-xSensor-Library (ESP-IDF projects: `esp32s3-sensor-bringup`,
the L432KC bring-up ported to the ESP32-S3-DevKitC-1 on `hw/esp32`). Each
project vendors what it uses with its own `sync_from_claude_itransport.sh`,
which records the commit in `SOURCE.txt`; fix bugs here, then sync.


- Develop on a `claude/...` branch, commit, push, then ask before
  opening a pull request. When asked, open it against `main` and merge
  it with a regular merge commit (not squash).
- Another Claude session sometimes merges into `main` at the same time
  (e.g. iNetTransport). Fetch `main` before starting work and before
  merging, and re-run the tests if it moved.
- Commit messages explain what changed and how it was verified. Never
  put a model name in commits, PRs or code.
- Every change that adds, changes, removes or fixes something gets an
  entry in `CHANGELOG.md`, in the same commit. Put it under
  `## Unreleased`, under today's date heading (add one if needed, newest
  first), and in the right group: Added, Changed, Removed or Fixed.
  Name what changed and link the pull request once it exists.
- Be explicit about what was not verified (hardware, STM32CubeIDE).

## History (October 2026)

1. Imported the work from the iTransport project chat (`itransport_update.zip`):
   the reorganised itransport, `SensorStateMachine`, and 11 header-only
   template sensor drivers with host tests.
2. Gave each folder its own `CMakeLists.txt`, added `HOST` builds and
   ctest, and restored the isensor/linux files the zip omitted.
3. Moved driver member definitions into `src/*.tpp`.
4. Moved the sensor folders into `isensor/` and made it a top-level
   module.
5. Removed `archive/` and the `STM32F207ZG_SafeRelay` CubeIDE project,
   a blank CubeIDE template to be recreated in its own repository (both
   are still in git history: the old main.cpp, main_linux.cpp,
   conversation_transcript.pdf, and the F207 HAL/FreeRTOS/lwIP headers
   used for STM32 compile checks).
6. Dropped the date suffixes: `iTransport_20261006` became `iTransport`
   and `safeTransport_20261004` became `safeTransport`.
7. Moved the PLC tag database and CIP tag server out of safeTransport
   into `PLCTransport/`.
8. Another session added `iNetTransport/` (W5500, ESP-AT, DHCP,
   `SpiBlockTransport`).
9. Built the STM32_Static_Lib_Src iTransport/iSensor libraries.
10. Wrote non-blocking MMC56x3 and LSM303DLHC drivers and moved those
    two libraries onto them.
11. Added DNS and SNTP to iNetTransport (`DnsClient`, `SntpClient`,
    `xNetInterface::resolve()`/`unixTimeMs()`), on the W5500's service
    socket and through the ESP-AT module's own commands.

12. Added `iDisplay/`: the SSD1306 driver and the GUI classes, ported
    from FeatherM0_Davis_ISS_Ethernet's `.ino` (`xDisplay` became
    `xScreen`) onto CMSIS-RTOS2 for the eventual STM32 port.
13. Long press and auto-repeat buttons (`Held`, `Repeat`) through
    `xGuiButtonGroup`'s timer.
14. HD44780 character LCD driver (PCF8574 and MCP23008 backpacks).
15. Added `iRadio/`: the Davis ISS receiver on an RFM69, written new
    (the sketch's DavisRFM69 is CC-BY-SA), and
    `SPITransport::setAddressBit()` for Semtech radios.
16. `iClock` and `Stm32RtcClock`; the Davis receiver timed by the STM32
    RTC, with DIO0 latched by the RTC timestamp unit.
17. MQTT 3.1.1 in iNetTransport: `MqttClient` (pure logic, QoS 0/1) and
    `xMqttClient` (its own thread over an `xClient`, on either interface).
18. HTTP/1.1 server in iNetTransport: `HttpLexer` cuts the stream into
    tokens on a FreeRTOS queue, `HttpConnection` (a state machine) builds
    requests and routes them; `xHttpServer`'s daemon creates a thread per
    client.
19. HTTP client for the L432's role as a transmitter: `HttpLexer`'s
    Response mode (chunked, to-close, 1xx), `HttpResponseReader`, and
    `xHttpClient` (caller's thread, no allocation, keep-alive).
20. The web server on lwIP (F207) as well as the W5500/ESP: `SocketNetDevice`
    on BSD sockets, tested over the PC's sockets and over lwIP itself.
    The PLC tags as read-only JSON (`PlcTagWebApi`), the UI served from
    files (`HttpStaticFiles`, with a built-in fallback page).
21. HTTPS and logins on the F207: `MbedTlsServer` behind `iTls.h`,
    `WebAuth` (sessions, roles, CSRF, lockout), PBKDF2 passwords, and
    allow-listed PLC tag writes with an audit log.
22. The UI on SPI flash (LittleFS) or an SD card (FatFs), uploaded from
    `/files.html` by an admin: `storage/`, `HttpFileStore`,
    `HttpFileAdmin`, `iLock`.
23. Pico (RP2040) and Pico 2 (RP2350) I2C, SPI and UART transports.
24. The sensor_fw design record merged into this file. The two-MCU
    safety relay: one loopback UART and one heartbeat UART per MCU,
    `DualChannelLink`, replacing the digital output between them that
    meant "my loopback is complete".
25. NMEA parser and u-blox GNSS driver (`isensor/ublox_gps`), configured
    over UBX (CFG-MSG/CFG-RATE or CFG-VALSET).
26. MediaTek MT3339 GNSS driver (`isensor/mtk3339`, PMTK commands); the
    NMEA parser and a shared `ByteRing` moved to `isensor/nmea`.
27. Debug log and pins for hardware testing with a Saleae (`DebugLog.h`,
    `Stm32DebugPort.h`, `tools/saleae/saleae_log.py`), hooked into
    SensorStateMachine, BusTransport, the GNSS drivers and
    DualChannelLink.
28. The RFM95 (SX1276) LoRa radio driver in iRadio, with a simulated
    air of SX1276s, and AES-128/AES-CMAC for the LoRaWAN MAC to come
    (US915, The Things Network, written in-house).
29. The LoRaWAN 1.0.4 Class A MAC (`lorawan::Mac`, `RegionUS915`,
    `LoRaWanFrame`, `xLoRaWanMac`), tested against a simulated TTN
    gateway and network server.
30. A MeshCore node on the RFM95 (`iRadio/meshcore`): group channels and
    signed adverts, flood sending with MeshCore's budget and
    listen-before-talk; SHA-256/HMAC and AES decryption in
    `iRadio/crypto`, Ed25519 from vendored Monocypher.
31. An ATWINC1500 Wi-Fi driver (`iNetTransport/winc1500`), written here
    against Microchip's host driver as the reference and checked by
    running that driver against the same simulated module; the L432
    bring-up firmware builds with it (`-DBRINGUP_WINC=ON`).
32. The SX1262 (`iRadio/sx126x`) on an `iBlockTransport`, with a
    command-level simulator on the same air as the SX1276s; Zephyr
    support (`ZephyrSpiBlockTransport`, `ZephyrSx126xPins`) and a
    MeshCore example for the RAK4631 (nRF52840), built against Zephyr
    v4.4.2; the radio loops' sleeps turned into kernel ticks.
33. `PicoSpiBlockTransport` (and `PicoSpiDma`, now shared with
    `PicoSPITransport`) for the SX1262 on the RP2040, and a MeshCore
    example for the RAK11310 built with the Pico SDK.
34. `PLCTransport/` moved, with its history, to its own repository,
    cgriffis46/PLCTransport.
35. `safeTransport/` moved, with its history, to its own repository,
    cgriffis46/safeTransport, together with what was written for it just
    before: a networked e-stop and lockout/tagout on a polled,
    timestamp-echoed, authenticated protocol, contactor feedback
    monitoring (`ContactorOutput`) and the protocol over UDP
    (`UdpSafetyLink`).
36. A BME680/BME688 gas sensor driver (`isensor/bme680`), checked against
    Bosch's own API run on the same simulated chip.
37. `SeaLevelBarometer` and `Hygrometer` (the L432 bring-up's barometer
    figure, to compare with a Davis console and weather.gov), and a
    BMP390/BMP388 driver (`isensor/bmp390`) checked the same way as the
    BME680's.
38. `iCan/`: the `iCan` interface and an MCP2515 driver, checked against
    the datasheet, three other drivers and a simulated bus; autowp's
    arduino-mcp2515 run against the same simulation.
39. `Stm32BxCan`: the STM32's own CAN behind `iCan`, tested by running ST's
    real HAL CAN driver on the PC over a simulated bxCAN.
40. The HMI on a serial terminal: `xTerminal`, `xTerminalKeys`,
    `xDisplayMirror` (panel and terminal together), the debug log's last
    lines (`dbg::setTap`, `xLogLines`, `xLogScreen`), `xShell` (set by
    the panel's rules), `xLabel`/`xCell` and `xTagTable`.
41. The ESP32: `EspIdfI2CTransport` (a worker task per bus on ESP-IDF's
    `i2c_master`) and CMSIS-RTOS2 on ESP-IDF's FreeRTOS
    (`EspIdfCmsisOs2.cpp`, tested on FreeRTOS's own kernel), so the `x*`
    drivers and xGui run unchanged; ESP32-xSensor-Library's ESP32-S3
    sensor bring-up built on them.
42. For the hydroponics DWC bucket's sensor box (an ESP32-S3, in
    cgriffis46/hydroponics-projects): the ESP32 1-Wire transport, the ADC
    scanner and `iAnalogInput`, pH and EC probes, the XGZP6857D pressure
    driver, and the tag JSON so the HMI page is served by the ESP32 itself.
43. `iWeather/rain`: the tipping-bucket rain gauge's logic (Claude-WX's
    gauge) for an L432KC node on FreeRTOS: debounce, rate, a monthly tip log
    on LittleFS, the logger task, MeshCore report and time sync, and the
    gateway's last hour / today.
44. A secure captive portal's parts for an ESP32 (the hydroponics bucket):
    `CaptiveDns`, `SocketUdpServer`, `CaptiveRedirect`, `WifiProvisioner`,
    `EspIdfWifi`, `EspIdfSettings`, `DeviceCert`, and WebAuth's users at
    run time.
45. The ATWINC1500 on a real module: the L432KC bring-up as an STM32CubeIDE
    project, MOSI held at 0x00 during STM32 SPI reads, the MISO report, the
    module updated to 19.6.1, Microchip's own driver captured as the
    reference, and our driver through start-up, join, DHCP, DNS and time.
46. `iWeather/wind` and itransport's `ModbusRtuMaster`: Claude-WX's wind vane
    (an RS485 AS5600 board) and the averaged wind, moved from a claude.ai
    session's `isensor_wind` onto `iTransport` and `iAnalogInput`.
47. Several connections at once on the ATWINC1500: a receive buffer per
    socket in `winc1500` (the shared one could deadlock two echo servers),
    the bring-up's test services with a thread per client, and
    `net_bringup.py --clients`.
48. Time-of-flight rangefinders for the Ethernet photoeye: `Rangefinder`,
    `vl53l1x` (VL53L1X and VL53L4CD, checked against ST's ULDs) and
    `vl53l0x` (checked against Pololu's library), each on a simulated chip.
49. The VL53L8CX multizone sensor on SPI (`vl53l8cx`), for the photoeye's
    zone grid, checked against ST's ULD run on the same simulated chip.
50. A simulated Davis ISS on the B-L475E-IOT01A's SPIRIT1: `DavisIss`,
    `IssSender`, the `spirit1` driver (checked against ST's own library on
    the same simulated chip), an end-to-end test to `davis_rfm69`, and
    bare-metal firmware (`iRadio/examples/stm32/l475_davis_iss`).
51. An HTS221 driver (`isensor/hts221`), checked against ST's own driver on
    the same simulated chip; the simulated ISS sends the board's temperature
    and humidity.
52. The ISM43362 Wi-Fi driver (`iNetTransport/ism43362`) for the
    B-L475E-IOT01A, on a simulated module that ST's own es_wifi.c also runs
    against.
53. The B-L475E-IOT01A Wi-Fi bring-up: `Stm32EsWifiSpiBus` (the module's
    SPI3 side) and FreeRTOS firmware that joins and serves echo.
54. AWS IoT Core from the B-L475E-IOT01A: `MbedTlsClient` (mutual TLS on
    mbedTLS, checked against OpenSSL), TLS in `xMqttClient`, and the bring-up's
    AWS build.
55. The B-L475E-IOT01A's QSPI flash: `iNorFlash`, `QspiNorFlash` on
    `iQspiBus`, `Stm32QspiBus` tested on ST's real HAL over a simulated
    QUADSPI, and LittleFS on the chip in the bring-up.
56. The B-L475E-IOT01A's web HMI: iDisplay's HMI page for the bring-up's
    panel, embedded in the firmware, kept on the QSPI flash and served with
    its live tags by `xHttpServer`.
57. The B-L475E-IOT01A's data log: the HTS221 and LPS22HB on I2C2, the RTC
    set from an HTTP Date header, and `CsvDayLog`'s daily CSV files on the
    QSPI flash, listed and downloaded through the web server.
58. Logins on the serial terminal: `iAuth` (PBKDF2 a step at a time, the
    user table and its blob, lockout) and `xShell`'s login, with the first
    admin made at the terminal on a new device.
59. `WebAuth` on the same user table as the terminal: one set of users for
    both, sessions that follow the table, the hash outside every lock.
60. Wi-Fi set up at the terminal on the B-L475E-IOT01A: the ISM43362's
    scan, `LittleFsBlob` stores for users and the network, `xShell`'s
    `wifi` commands and screen, and the bring-up's console on USART1.
61. The B-L475E-IOT01A bring-up's SRAM1 freed: the large fixed objects and
    part of the FreeRTOS heap (heap_5, two regions) moved to SRAM2.
62. The B-L475E-IOT01A's examples (the bring-up, the ST trace and the
    simulated Davis ISS) moved to their own repository,
    cgriffis46/STM32_L475_Examples, with the modules they use vendored.
63. `iMicroPython`: MicroPython's embed port as the PLC's interpreter, user
    programs precompiled to .mpy, the tags through a `plc` module.
64. User programs from the console: xShell's `prog` commands and upload
    tool, `xMpThread` (the program's RTOS thread) and `LittleFsProgramStore`.
65. A Modbus TCP server, reads only (`iNetTransport/modbus`), over the HMI's
    tags, checked with pymodbus over real sockets.
66. `iVision`: a Raspberry Pi vision node's phase 0. 1D and QR codes read by
    ZXing-C++ from libcamera's frames, sent as JSON to AWS IoT Core over
    iNetTransport's MQTT and TLS on `linux_rtos`; tested through libcamera's
    virtual camera and a local mosquitto.
67. iVision's decode bench (`DecodeBench`, `decode_bench_host`) and the
    Coral Dev Board Micro's build of it: ZXing on the i.MX RT1176's M7 under
    coralmicro, checked against the PC under QEMU.
68. The VL53L7CX (`isensor/vl53l7cx`) on I2C: `I2cBlockTransport`, and
    vl53l8cx made an engine (`vl53lmz`) both chips share, checked against
    ST's own L7CX code on the same simulated chip.
69. Barcodes chosen by a customer's MicroPython script: `re` in iMicroPython
    with `{m,n}` and a step budget, checked against CPython; the `barcode`
    module; iVision's `ScriptFilter` and `barcode_node --script`.

## Open items

- Web security: the captive portal's parts and run-time users exist (see
  above), but none has run on an ESP32 or been compiled with ESP-IDF's
  toolchain. How each OS's sign-in sheet takes a self-signed certificate
  is unknown (general knowledge says some balk). No mDNS responder yet.
  HTTPS has not run on an F207 or an ESP32: handshake time and RAM there
  are estimates.
- The B-L475E-IOT01A web HMI: not run on the board. How fast the ISM43362
  serves the page, how a browser's extra connections fare with two sockets,
  and the heap's low point are unknown. Read only; uploads and edits need
  HTTPS and WebAuth on the board (about 30 KB of heap a TLS connection).
- The B-L475E-IOT01A console and Wi-Fi set-up: not run on the board or in
  PuTTY with this firmware. Unknown: the scan's real answer (from ST's code),
  a login's PBKDF2 time on the M4, the console thread's stack, the arrow keys
  in PuTTY. No factory reset (erasing `/etc/users`) yet. The passphrase is
  in the clear on the flash.
- The B-L475E-IOT01A data log, time and sensors: not run on the board.
  Unknown:
  - whether `TIME_URL` answers through the module, and whether the LSE
    starts;
  - the sensors' addresses (ST's BSP's);
  - how long an append, and the hourly free-space walk, hold LittleFS's
    lock (web clients wait on it);
  - the bring-up thread's stack with the log (3 KB; the stats line shows
    what's left).

  The time isn't authenticated (plain HTTP); a browser setting it was left
  out for the same reason. Not done: the log's own config at run time,
  daylight saving, records to AWS, deleting files from the web.
- Storage: `SpiNorFlash` and LittleFS have run only against
  `SimSpiNor`, and FatFs only on a RAM disk. No real chip, card, SDIO or
  CubeMX FATFS project yet. `SpiNorFlash` uses single SPI at 4 KB erase
  granularity (no memory mapping). `QspiNorFlash` (the MX25R6435F) has run
  only against `SimQspiChip`, and `Stm32QspiBus` only on ST's HAL over
  `SimQuadSpi` (register rules general knowledge); not on the board. No
  memory-mapped mode, DMA, 32 KB/64 KB erases, suspend/resume, 4-byte
  addresses or wake from the QSPI interrupt (the bring-up sleeps a tick a
  wait). FatFs's commit isn't atomic
  (it deletes, then renames). A constantly-read file can make a commit
  wait up to `busyWaitMs`.
- ATWINC1500: run on one module through start-up, join, DHCP, DNS, time,
  accepts, echo up to 16 KB, 50 connections in a row and rejoining after
  a lost network (see above); not yet throughput, or more than one
  connection at once (the bring-up now serves three echo clients, each on
  its own thread: `net_bringup.py --wifi --clients 3`, run only on the PC
  so far, in `BringupServices_test` and the script's self-test). The simulator follows
  Microchip's driver, not the module (timing, dummy bytes and the
  firmware's behaviour are guesses where the driver doesn't pin them
  down). Arduino
  splits block transfers into 248 byte pieces; ours go in one (a SEND up
  to 1488 bytes, a RECV reply's data up to 1572), and the echo to 16 KB
  on the module carried them (1460 byte segments read whole; nothing in
  the driver or `Stm32HalSpiBlockTransport` splits them). No TLS on the module,
  UDP, power save, AP/provisioning, scanning, WPS, 802.1X/WEP, SNTP server
  choice or OTA. Firmware 19.6.1 matches 19.5.2's driver for every message
  captured (see above); 19.7 is unknown.
- `SocketNetDevice` has not run on an F207 or an ESP32: compiled for
  Cortex-M3 against lwIP 2.2.1 with CubeMX-like options, and run over lwIP
  on a PC. No Xtensa toolchain was used for the ESP32.
- PLCTransport's open items (the registry's lock, `PlcTagClient`,
  EtherNet/IP encapsulation, OPC-UA) are in its own repository.

- None of the drivers or libraries has run on hardware. The MMC56x3,
  LSM303DLHC and HMC6352 sequences come from datasheets only.
- `ublox_gps`: not run against a receiver; UBX numbers not checked
  against u-blox's own documents. No baud rate change (CFG-PRT /
  CFG-UART1-BAUDRATE), no UBX-NAV-PVT, no other makers' setup commands
  (Quectel).
- `iaqcore` (ams iAQ-Core C/P): not run against a module. Read only: the
  datasheet warns that addressing it with the write bit can leave it
  uncontactable, so the driver never calls `checkDevice()` and an
  application must not write-probe 0x5A in a bus scan. The BUSY retry
  count and gap are own choices.
- `bme680`: not run against a chip; Bosch's datasheet not read (its
  API is the reference). Bosch's BSEC (IAQ) is closed source and not used.
- `bmp390`: not run against a chip; Bosch's datasheet not read (its API
  is the reference). The reset values in `SimBmp390` and drdy clearing on
  a data read are general knowledge.
- `teseo`: not run against a module; `$PSTMSETPAR`'s value format and
  whether `$PSTMSRR` is needed after a save are unverified (ST's GetPos
  does it). No fix rate, PPS, dead reckoning, odometer or baud settings.
- `bno085`: a scaffold only: no SHTP reports (rotation vector, etc.),
  no commands, no `pBNO085` for Linux.
- `mtk3339`: not run against a module. No baud rate change (PMTK251),
  no LOCUS logging, standby or firmware query (PMTK605).
- The STM32CubeIDE projects were checked with arm-none-eabi-gcc using
  their `.cproject` settings, but have not been opened in CubeIDE.
- Deferred, roughly in order (safety items: see safeTransport's
  CLAUDE.md): `iTransportWifi` (for PLCTransport's `PlcTagClient`); real EtherNet/IP
  encapsulation; OPC-UA; a ROS2 altitude publisher from `pBMP280` (RPi5),
  the KR260 zone controller.
- `iDisplay`: the HD44780 driver covers the I2C backpacks only (not
  direct GPIO, not the 74HC595/SPI side). FeatherM0_Davis_ISS_Ethernet's screens have not
  been moved onto it. The terminal has run in PuTTY on a real UART (the
  L432KC bring-up, see above), but not minicom or screen. The arrow keys
  there, `xShell`'s commands and `xDisplayMirror` have run only against
  the test's VT100 model (typing and Backspace at a prompt have run on
  the board); no JSON description of `xCell` layouts yet. A password with
  `kCharsetPrintable` needs command glyphs outside ASCII, which only the
  HD44780 (custom characters) can draw; no Wi-Fi network list screen
  (no driver scans yet).
- `iRadio`: not run against an RFM69 or an ISS.
- The simulated ISS (`spirit1`, `l475_davis_iss`): run on the board
  (2026-12-06) and heard by a Vantage Vue console: wind, rain, temperature
  and humidity shown right; UV and solar not checked (a Vue has neither),
  and (2026-12-07) synced by the owner's Flipper Zero Davis receiver
  project (outside these repositories; its first test; what it decoded not
  reported here), with the Vue console reading it the same day,
  nor a VP2 console, nor the Vue ISS's own packet sequence (supercap and
  solar panel voltages: we send the VP2's). Not checked: the SPSGRF crystal's error (20 ppm
  is 18 kHz), the SPIRIT1 datasheet (ST's library is the reference), the
  board's schematic (pins from ST's example and BSP). Only transmit; no
  RX, CSMA, low power or other sensors' packet sequences (VP2 ISS only).
  The HTS221 on the board reads the board's air, warmed by the MCU and the
  radio a few cm away: not a shielded outdoor reading.
- `davis_sx1276`: not run against an RFM95 or an ISS; FSK values from
  LoRaMac-node, not Semtech's datasheet. Not checked: the AFC sign
  against the RFM69's FEI, RegOpMode's reset value, the preamble detector
  and RX bandwidth on air, whether RegRssiThresh should gate RX (RxTrigger
  RSSI), re-calibration on temperature change (RegImageCal TempChange),
  and the ARM build (no arm-none-eabi here; gnu++14 -fno-exceptions
  -fno-rtti on the host only). Not time-shared with `rfm95` (LoRa) yet. `Stm32RtcClock` not run
  on a chip (compiled against the F407/L432/L476 HAL headers only). Repeater packets are
  delivered on request but never used for timing; no transmit.
- `rfm95`: not run against an RFM95; register values not checked
  against Semtech's datasheet (LoRaMac-node and arduino-LoRa agree).
  No FSK mode, no channel activity detection (CAD), no frequency hopping
  (FHSS), no RFO output (the RFM95W only brings out PA_BOOST).
- LoRaWAN: never joined a real network; only the simulated server.
  Frames checked against lora-packet, timing and rules against
  LoRaMac-node's code, not against the LoRaWAN or RP002 documents
  themselves (not downloaded here). US915 only; no Class B/C, ABP, 1.1,
  rejoin. The session store holds the keys in the clear. FCntDown can
  lag by the downlinks since the last save (a replay of those would be
  accepted after a reset). MAC answers that don't fit wait for the next
  uplink (the application sends one). No RTC-backed GPS time from
  DeviceTimeAns yet (the event carries it).
- MeshCore: never run on air with real MeshCore devices; checked against
  MeshCore's own code built on a PC and a simulated repeater. Not a
  repeater; no direct/anonymous messages, ACKs, path learning, transport
  codes (regions), multipart, trace or CAD. The US preset is remembered,
  not checked (api.meshcore.nz unreachable here). Group packets have no
  sender authentication and a 2 byte MAC (MeshCore's design). Identities
  are Monocypher's 64 byte form (seed | public key), not MeshCore's
  expanded orlp form: a MeshCore device's exported identity can't be
  loaded.
- `sx126x`: not run against a radio; values from LoRaMac-node and
  RadioLib, not Semtech's datasheet (it couldn't be downloaded here).
  The BUSY window right after chip-select rises (up to ~600 ns,
  general knowledge) is covered only by re-reading BUSY. No FSK, CAD,
  RX duty cycle, LR-FHSS, SX1261 low power PA, or warm sleep; the STM32WL
  needs a SUBGHZSPI transport and `iPins` on its RFBUSYS flag (not
  written).
- RAK11310: not run on the board; pins and settings from MeshCore (and
  through it RAK's library), not RAK's schematic; built for the `pico`
  board (the RAK11300's flash chip and boot stage not checked). Its
  identity is new at every start and it has no clock.
  `PicoSpiBlockTransport` has run only on the simulated RP2040/RP2350
  (the simulation runs a DMA transfer in one step; real timing and FIFO
  behaviour are the Pico SDK's).
- RAK4631: two settings disagree between Zephyr's devicetree and
  MeshCore/Meshtastic/RAK's library: the TCXO voltage (3.3 V vs 1.8 V)
  and P1.05 (active-low RX enable vs a supply held high). The example
  follows MeshCore; check against RAK's schematic. Its identity is new
  at every start (keep it in Zephyr settings) and it has no clock.
  Not run on the board.
- Zephyr: the isensor `x*` drivers' `sleep(ms)` passes ms to `osDelay()`,
  which takes kernel ticks, as the radio loops did; turn them into ticks
  the same way (`RadioOsTicks.h`) before using them under Zephyr's
  CMSIS-RTOS2 (FreeRtosTransport's timeouts are given in ticks already).
- `mcp2515`: not run against a chip. No acceptance filters, one-shot
  mode, TX abort, sleep/wake-up or RXnBF pins. How many frames it keeps
  up with depends on the SPI clock and the thread (the simulation's 10 us a
  step is a guess). The NUCLEO-L476RG with the SparkFun shield is the
  first board (5 V logic levels: see above).
- `Stm32BxCan`: not run on a chip. The simulated bxCAN's register rules are
  from memory of ST's reference manual (RM0351 not read here); whether the
  MCR RESET bit also clears TEC/REC is assumed (the simulation says yes).
  No filters beyond accept-all, FIFO 1, time-triggered mode, sleep/wake-up
  or CAN2/CAN3 filter splitting; the F1's HAL (a different CAN API in old
  versions) not checked.
- ESP32: `EspIdfI2CTransport`, the CMSIS-RTOS2 shim and the ESP32-S3
  bring-up have not run on a chip; the shim has run on FreeRTOS's kernel on
  a PC (one core), not ESP-IDF's SMP port, and the bring-up only in QEMU
  (no I2C there). No ESP32 SPI or `iBlockTransport` transport yet.
  `EspIdfAdcScanner`, `xgzp6857d` and the probes have run only on the PC
  behind stand-in ESP-IDF headers; none compiled with ESP-IDF's toolchain
  here (its install wasn't allowed in that session). `EspIdfOneWireTransport`
  has been built with ESP-IDF v5.3.2 (in the ESP32-S3 bring-up) and booted
  in QEMU, never with a DS18B20 on the line.
- `iWeather/rain`: not run on a board. Not written yet: the L432 node
  application (DS3231 -> `TimeBase`, the reed EXTI, the SX1262 and
  `meshcore::Node`, the report task, battery), the ESP32 gateway (an ESP32
  `iBlockTransport` for the SX1262, Wi-Fi, SNTP, the WU upload), and a log
  dump (serial or the web server). The rate rule is general knowledge;
  WU's fields are from openHAB and pywws, not WU's own page. The rain node and gateway on MeshCore depend on a
  private channel key (2 byte MAC, no sender authentication).
- `iWeather/wind`: not run on a board or with a real Modbus device. Not
  written yet: the vane board's firmware (an RTU slave on the STM32G031, the
  AS5600 over I2C, `WindVaneRegisters.h`), its PCB and the vane cap's mount
  for it (the cap is drawn for Adafruit's 6357 breakout), an anemometer
  driver, configuring the board's address/baud from the host (registers
  exist, no helper), and an `x*` thread for master and vane. `reversed` for
  Claude-WX's vane to be checked on the bench. Which board reads the bus
  (the RAK4631 with an RS485 module, or the L432KC) isn't decided here.
- Time-of-flight: none of `vl53l0x`, `vl53l1x`, `vl53l7cx` or `vl53l8cx` has run on a
  chip (the VL53L0X on the bench is first). `vl53l8cx`: the simulator's
  firmware protocol is what ST's ULD expects, not the chip (timing, DCI
  starting values, what the firmware does with a bad command, how a
  multi-byte write over 0x7FFF behaves are guesses); SPI speed and DMA from
  flash on the F207 untested (ST's Arduino library defaults to 5 MHz). What's unverified: the datasheets weren't
  read; the L1X/L4CD soft reset (ST's full API, not the ULDs) on the L4CD;
  a STOP between the index and the read on the L4CD (Pololu's L1X does it);
  the simulators' timing, boot times and reset values (made up where the
  references don't say); the L0X range status meanings and 8190/8191 for no
  target (general knowledge). Not written: the photoeye application
  (teach-in, thresholds, the web/PLC tags), several sensors on one bus
  (XSHUT and address change), the VL53L5CX. `vl53l7cx`: the same
  simulator guesses as vl53l8cx's, plus the I2C framing (one index then data;
  a read's STOP), what the chip does with an index past 0x7FFF, and the MCU
  wake through page 1 0x20 (the simulator needs it; ST's code does it);
  `I2cBlockTransport` hasn't run on a bus.
- AWS IoT: `MbedTlsClient` and xMqttClient over TLS have run only on the PC
  (OpenSSL and mbedTLS servers); the AWS build has never connected to AWS or
  run on the board. No clock, so no certificate dates checked (an SNTP
  client over the module's UDP, or the time from an HTTP Date header, would
  give one). The key is in flash in the clear. No Device Shadow, Jobs, OTA,
  fleet provisioning or port 443 (ALPN is there, untried with AWS). Handshake
  time, heap and stack on the M4 are estimates.
- ISM43362: not run on a module; the bring-up firmware and
  `Stm32EsWifiSpiBus` are written and built, not run (WAKEUP's level and
  how fast READY falls after the last word are unknown); SPI3 not shared
  with the SPIRIT1 yet; no UDP sockets for the host (only the responder),
  TLS (the module's own), static addresses or SNTP; the AP and the
  responder not run on a module. See its section for what's unverified.
- iMicroPython: not run on a chip or under a real RTOS (only the
  std::thread CMSIS stand-in); the upload tool run only against a pty, not a
  board's UART; no Feather F405 firmware. No scan cycle, input/output image
  or per-pass watchdog yet (the owner's: later). STM32_Static_Lib_Src's
  iDisplay projects carry `xShellProg.cpp` since its sync of ee8aab6
  (2026-12-19, compile-checked only).
- Scripts choosing barcodes (iVision `--script`, iMicroPython's `re` and
  `barcode`): run only on a PC; not on a Pi, the Coral or the L475 (whose
  firmware doesn't build `re` yet: about 5 KB of flash more). In triggered
  mode a trigger whose codes the script all passes over sends nothing.
- iVision: not run on a Pi, with a real camera (only libcamera's virtual
  pipeline on a PC) or against AWS IoT Core (only mosquitto). Decode times
  on a Pi, printed labels, the Global Shutter Camera's exposure control
  and timestamps unknown. No GPIO trigger (stdin only), systemd unit,
  Hailo, or settings from the cloud.
- The Coral decode bench: not run on the board. Unwinding across its
  ITCM/OCRAM split is checked only statically (QEMU's layout is flat). The
  camera orientation, exposure and the M7's decode times are unknown.
- `iTransport/itransport/REMOVED.txt` is left over from the zip import;
  the files it names are already gone.

## Future projects

Ideas the owner has put down for later (not started; nothing here is
designed or verified):

- Our own firmware for the ISM43362 Wi-Fi module (the owner's, 2026-12-15).
  The module is an STM32F205 with a Broadcom/Cypress BCM43362 radio on SDIO
  (general knowledge, not checked against a datasheet), the same pair as the
  Particle Photon's P0, whose Device OS (open source) drives it; Cypress's
  WHD (Apache-2.0) is believed to support the 43362. The radio's own
  firmware stays Broadcom's binary blob; the F205 side would be ours: lwIP,
  and a host protocol of our own over the SPI link in place of the AT
  commands (no P? polling to hang on; events on READY), the F205's GPIOs,
  EXTI and ADC usable. Needs the module's internal wiring (not published
  that we know of) and reflashing the F205 through ST's passthrough
  bootloader (`update_Wifi.bat`'s route), keeping Inventek's image to go
  back. Weeks of work; the stock firmware is stable since the P? change.
- Our own Wi-Fi radio (the owner's, 2026-12-15): an FPGA generating and
  receiving I/Q for a digital radio front end, eventually a Wi-Fi module of
  our own. Far off; nothing scoped yet.
