# Changelog

All notable changes to this project are recorded here. The format is
based on [Keep a Changelog](https://keepachangelog.com/en/1.1.0/).
There are no tagged releases yet, so changes are grouped by date and
pull request, newest first.

## Unreleased

### 2026-12-19

#### Added

- `iNetTransport/tools/modbus_poll.py` ([#112](https://github.com/cgriffis46/Claude-iTransport/pull/112)) (pymodbus 3.x): reads a Modbus TCP
  server's input registers once a second, reconnects after each failure and
  prints the client's own port at each connect (to match a board's trace),
  then a count of good reads, failures and connections. Reads only. Run here
  against a raw-socket server that answered one request with HTTP (as the
  board's crossing did): reported, reconnected, read again. Not yet run
  against the board.

- ISM43362 ([#112](https://github.com/cgriffis46/Claude-iTransport/pull/112)): `Param::doubleClaimMs` (10 s). A `P?` that shows a peer (its
  address and client port) which another socket holds, or let go of within
  that time, resets the module instead of taking the connection a second
  time (`stats().doubleClaims`). On the board (2026-12-19, the L475
  bring-up with web on 80 and Modbus TCP on 502) one browser connection was
  shown on both sockets, served and let go by each, and the module then
  took no connection for minutes. Two TCP servers can't be told apart on
  that module firmware, so the guard only limits the damage: run one.
  `SimIsm43362::mirrorTo` and `showPeer()` model it (made up);
  `Ism43362_test` 800 checks, 3 deliberate breaks caught. Not run on the
  board yet.

- Barcodes chosen by a customer's MicroPython script ([#111](https://github.com/cgriffis46/Claude-iTransport/pull/111)):
  - iMicroPython: MicroPython's `re` (re1.5) with `{m}`, `{m,}`, `{m,n}`,
    `{,n}` spelt out by our own expander (`upy_re_expand.c`: counts up to
    1000, 1024 characters spelt out; a capturing group takes only `{1}`),
    a step budget a match (`Config::regexMaxSteps`, 100000; past it a
    catchable `RuntimeError`), and 16-bit jumps in re1.5 (its 8-bit ones
    refused `[0-9A-Za-z]{1,20}`). Both re1.5 changes are patches applied by
    `tools/gen_embed.sh` (`patches/`).
  - iMicroPython: the `barcode` module (`barcode.next([ms])`,
    `barcode.accept(code[, label])`) over a host's `upy::iCodeSource`.
  - iVision: `ScriptFilter` and `barcode_node --script x.mpy`
    (`--script-heap`, `--regex-steps`, `--script-queue`): only the reads
    the program accepts are sent, labelled (`"label"`), numbered from 1; a
    program that fails stops reads, never lets them through unfiltered; the
    status carries `script`, `script_accepted`, `script_dropped`.
  - Checked: `re_check` compares 20000 random patterns a run with CPython's
    `re` (seeds 1..10: no difference beyond the documented refusals and
    budget stops); `upy_test` 122, `vision_script_test` 47,
    `barcode_node_script_test` 11, `barcode_node_mqtt_test` 35,
    `vision_core_test` 158; iMicroPython under ASan/UBSan; 3 deliberate
    breaks caught. Cortex-M4F -Os: about 5.9 KB of code for `re`, the
    expander, the budget and `barcode`, no warnings.
  - Not run on a Pi, the Coral or the L475.

- iVision decode bench ([#108](https://github.com/cgriffis46/Claude-iTransport/pull/108)):
  - `ImageScale` (area resampling into a frame) and `DecodeBench`: the test
    images at six scales, then grey and noise frames, with a line for each
    case.
  - `decode_bench_host`, the PC tool, with the ctests
    `decode_bench_host_324` and `_fast`.
  - `PnmImage::parse()`, which reads from a buffer; `load()` now uses
    stdio.
  - The same bench and a live camera loop for the Coral Dev Board Micro's
    Cortex-M7 (`examples/coralmicro/decode_bench`, on coralmicro). ZXing is
    built there with exceptions, RTTI and the full libsupc++ (newlib-nano's
    can't unwind), with its code in OCRAM.
  - A QEMU check (Cortex-M7, `mps2-an500`) that compares the board build's
    output with the PC's.
  - Checked:
    - `vision_core_test` 154, also under ASan/UBSan and for aarch64 under
      qemu.
    - At 324x324: 43 cases, 30 read, 8 missed, no wrong or false reads.
    - With GCC 10.3.1, QEMU and the PC agree on 113 lines; a deliberate
      break without the full libsupc++ failed.
    - The Coral app links with Arm's toolchain (223 KB of ITCM).
  - Built with Arm GCC 9-2020-q2, Coral's own toolchain. Its full
    libsupc++ has unwind tables, and the QEMU check agrees on 113 lines with
    it. The app defines its own verbose terminate handler, which keeps the
    32 KB demangler out of ITCM.
  - Not run on the board.

#### Changed

- CLAUDE.md ([#110](https://github.com/cgriffis46/Claude-iTransport/pull/110)): the iMicroPython open item no longer says STM32_Static_Lib_Src
  needs `xShellProg.cpp`; that repository's iDisplay projects carry it since
  their sync of ee8aab6 (cgriffis46/STM32_Static_Lib_Src#19).

#### Removed

- `iNetTransport/tools/__pycache__/web_load.cpython-313.pyc` ([#112](https://github.com/cgriffis46/Claude-iTransport/pull/112)), a Python bytecode
  cache committed with `web_load.py` by mistake; `.gitignore` now leaves out
  `__pycache__/` and `*.pyc`.

### 2026-12-17

#### Added

- `iVision`, a Raspberry Pi vision node, phase 0: 1D barcodes and QR codes
  read with ZXing-C++ v2.3.0, each read sent as JSON to AWS IoT Core over
  MQTT and mutual TLS. The MQTT and TLS code is iNetTransport's, on
  `linux_rtos`. No Modbus.
  ([#108](https://github.com/cgriffis46/Claude-iTransport/pull/108))
  - The core: `FrameSlot` (one frame deep, newest wins), `BarcodeNode`
    (continuous or triggered with NoReads), `BarcodeFilter`, `BarcodeJson`
    and `MqttBarcodeSink` (an outbox).
  - `ZXingDecoder`, with GS1 DataBar left out of "1d" (it read codes out of
    noise) and a length and check-digit guard on ITF (a partial read was
    seen).
  - `LibcameraCamera`.
  - The `barcode_node` program: certificate dates are checked on the Pi;
    the will and the last status say "offline".
  - Checked by `vision_core_test` (110), `zxing_decoder_test` (96),
    `libcamera_virtual_test` (19, on libcamera's virtual camera, with a
    stand-in for /dev/udmabuf in containers) and `barcode_node_mqtt_test`
    (30, against mosquitto requiring client certificates). The MQTT test
    also passed with ASan/UBSan, and built for aarch64 under qemu.
  - Not run on a Pi, with a real camera or against AWS.

- `I2cBlockTransport` (itransport) ([#107](https://github.com/cgriffis46/Claude-iTransport/pull/107)): an `iBlockTransport` over I2C for chips
  with a 16-bit (or 8-bit) index and auto-increment. A write is one transfer
  (the index, then the data straight from the caller's buffer); a read is the
  index, a STOP, then the data, as ST's VL53L7CX datasheet (DS13865 Rev 8,
  figures 13 and 15) draws it. `Stm32HalI2cBlockTransport` puts it on ST's
  HAL (`HAL_I2C_Mem_Write_IT`, `Master_Transmit_IT`, `Master_Receive_IT`,
  finished by the existing `Stm32I2CItCallbacks.cpp`).
  `i2c_block_transport_test`.
- `vl53l7cx<TTransport, N>` (isensor/vl53l7cx) ([#107](https://github.com/cgriffis46/Claude-iTransport/pull/107)): ST's VL53L7CX (Adafruit's
  breakout) on I2C, following ST's ULD "VL53L7CX_1.2.3" (stm32duino's
  VL53L7CX 1.0.3) step for step; ST's firmware and tables vendored unchanged
  in `third_party/st`. `xvl53l7cx` for CMSIS-RTOS2. `vl53l7cx_test` on the
  simulated chip over the real `I2cBlockTransport`; `vl53l7cx_ref_test` and
  `vl53l7cx_ref4_test` (`-DVL53L7CX_REF_DIR`) run ST's own class on the same
  simulated chip over its I2C code: 200 random chips and set-ups each, the
  same registers, writes in the same order, DCI values and data blocks, 600
  random frames value for value, and again after a stop and reconfigure.
  Not run on a chip.

#### Fixed

- ISM43362 ([#109](https://github.com/cgriffis46/Claude-iTransport/pull/109)): `join()` of the network the module is already on (same SSID and
  passphrase, as a station, link up) now sends nothing and reports LinkUp
  again, so `xWifi::join()` returns true at once (`stats().joinsKept`). On
  the board (2026-12-17, image 1216c) a `wifi join` of the joined network
  went CD and C0, and every server start after it was refused "Already
  Connected" until the refusal window reset the module. A join of another
  network on a module that has joined or run sockets now leaves by a module
  reset instead of CD, as a start of the access point already did
  (`stats().joinResets`); a new passphrase for the same SSID still goes CD
  and C0. Checked: `Ism43362_test` (764 checks; new: nothing sent for the
  joined network, its server untouched; another network by a reset; a
  server listening at the first try after it with
  `SimIsm43362::rejoinStaleSockets`, which CD fails), 2 deliberate breaks
  caught; iNetTransport 55/55 with ISM43362_REF_DIR. On the board (1217a,
  2026-12-18) `wifi join` of the joined network answered in 0 ms with no
  reset; another network not tried on the module.

#### Changed

- `vl53l8cx` ([#107](https://github.com/cgriffis46/Claude-iTransport/pull/107)) is now `vl53lmz<TTransport, TChip, N>` (`vl53lmz.h`) with the
  VL53L8CX's traits (`vl53l8cx.h`), the engine `vl53l7cx` shares; the names
  `vl53l8cx<TTransport, N>` and `xvl53l8cx` stay. It reads the ID first
  (0xF0 and the chip's revision, as ST's `is_alive()`; another chip fails,
  `wrongChip()`), then writes page 2 as ST's `is_alive()` does, and runs on
  I2C too (an `I2cBlockTransport`: the plain index, a 1 s bus timeout).
  `vl53l8cx_test`, `vl53l8cx_ref_test` and `vl53l8cx_ref4_test` pass
  unchanged; the ref tests now call ST's `is_alive()` first and also compare
  every one-byte register write in order.

### 2026-12-16

#### Changed

- ISM43362 ([#106](https://github.com/cgriffis46/Claude-iTransport/pull/106)): a server's set-up defaults to P8=1 and no PK again
  (`Param::backlog` 1, `Param::keepAliveMs` 0; 2026-12-15 made them
  Inventek's 6 and 3000). On the board, under four web_load clients, the
  module's server with 6 and 3000 stopped taking connections after "[TCP SVR]
  Error getting IP address of connected TCP client" and stayed so until a
  module reset, P? still saying it ran; with 1 and no PK it served about 125
  a minute for 5 minutes and recovered. Both stay settings. Checked:
  `Ism43362_test` (the default sequence and Inventek's), iNetTransport 55/55.

#### Fixed

- ISM43362 ([#106](https://github.com/cgriffis46/Claude-iTransport/pull/106)): an "Accepted" message whose port is none of the driver's servers'
  ports now sends a P? to every listening server. On the board with P8=6 and
  PK=1 (2026-12-16) the module announced every connection (76 of 77) as
  "Accepted 192.168.1.216:61127", the browser's own port, where on
  2026-12-08 it gave ":80"; the driver matched that against port 80, so no P?
  followed an announcement ("0 after an Accepted") and each accept waited for
  the 2 s fallback. Such an announcement doesn't start a listen again when P?
  shows no peer (only one naming the socket's port does).
  `SimIsm43362::acceptPeerPort`. Checked: `Ism43362_test` (the minute of
  browsers with the client's port: 20 of 20 P?s after an Accepted, the
  slowest accept 256 ms; with the fix taken out 0 and 1815 ms, as on the
  board), iNetTransport 55/55. Not run on the board.

### 2026-12-15

#### Changed

- ISM43362 ([#106](https://github.com/cgriffis46/Claude-iTransport/pull/106)): a server's set-up is now Inventek's multi-accept recipe (its
  AT command table and TCP multi-accept flow chart, the owner's copies):
  P1=0, P2, P8=`Param::backlog` (6, held to the chart's 0..6; was always 1),
  PK=1,`keepAliveMs` (3000; 0 leaves it out), P5=11. ST's
  ES_WIFI_StartServerSingleConn sends the same PK=1,3000. With backlog 1
  the module likely refused a second browser's connection while serving one
  (general knowledge of listen queues, not seen on the module).
  `SimIsm43362` records P8 (0..6) and PK per socket. `Ism43362_test`: the
  order, the settings, a client sends neither. Not run on the board.

- ISM43362 ([#106](https://github.com/cgriffis46/Claude-iTransport/pull/106)): after a start refused "Already Connected" the next command sends
  P0 again. Inventek's C6.2.1.11 firmware, decompiled with Ghidra, answers so
  when the selected socket's slot is in use, and every P5/P6 acts on the
  socket P0 last selected: a P0 the module didn't take sends a start to
  another socket's running server. `SimIsm43362`: `ignoreSelects` (made up),
  `busyAlreadyConnected` (the decompiled rule), and a running server keeps the
  port it was bound to through a later P2. `Ism43362_test`'s new case: a
  listen on socket 1 misdirected to socket 0, refused, then sent P0 again and
  taken, no reset; caught when the re-select is removed. Whether the board's
  module (C3.5.2.7) mixed up its selection isn't known.

- ISM43362 ([#106](https://github.com/cgriffis46/Claude-iTransport/pull/106)): server starts refused "[TCP  RC] Already Connected" now reset the
  module when 6 come within 30 s on any sockets (`Param::staleWindowCount`,
  `staleWindowMs`), whatever started between them, and the 2-in-a-row rule
  counts each socket apart. On the board, under four web clients with the
  link up, the web server's P5=11 and the UDP responder's P5=1 were refused
  in turn for minutes (errors 103 to 315 in 8 min) with no reset: the shared
  in-a-row count was likely cleared by the starts that worked between them.
  `stats().alreadyRefused` counts the refusals. `Ism43362_test`: each
  socket's starts refused and taken in turn (`SimIsm43362::staleAlternate`,
  made up) reset within the window, and without it 175 refusals go by with
  none, as on the board; both servers, or the responder alone, refused with
  the link up. 3 deliberate breaks caught. Not run on the board.

#### Added

- iDisplay's shell ([#106](https://github.com/cgriffis46/Claude-iTransport/pull/106)): `wifi trace [n]` (admin; 200 by default, 0 stops it,
  5000 at most) through `iWifiSetup::trace()` (false by default: "no trace
  here"). `shell_auth_test` 199.

#### Removed

- ([#106](https://github.com/cgriffis46/Claude-iTransport/pull/106)) The L432KC ATWINC1500 bring-up's CubeIDE `.cproject` no longer passes a
  Wi-Fi network and passphrase on CMake's command line: they come from the
  git-ignored `Core/Inc/wifi_secrets.h` (copy `wifi_secrets.h.example`), as
  `config.h` already allowed.

#### Added

- iNetTransport `modbus/` ([#106](https://github.com/cgriffis46/Claude-iTransport/pull/106)): a Modbus TCP server, reads only (function codes
  01-04; every other one answered exception 01, so nothing can be written).
  `ModbusTcp` (the MBAP and PDU codec, pure logic), `ModbusTagMap` (coils,
  discrete inputs and registers over an iDisplay `iTagSource`, the HMI's
  tags: Bool, Int16, UInt16, Int32, UInt32, Float32, a scale, high word
  first by default; an unmapped address is exception 02, a value that
  doesn't fit 04, never clamped) and `hw/freertos/xModbusTcpServer` (one
  connection on an `xNetInterface`, port 502, pipelined requests, an idle
  timeout, never spinning when its listen ends). Tests: `modbus_tcp_test`
  (60 checks, ASan/UBSan) and `xModbusTcpServer_test_linux` (36: a raw
  client and pymodbus 3.16.3 over real sockets on `linux_rtos`; TSan clean);
  7 deliberate breaks caught. Not run on a board; not in the L475 bring-up
  yet.
- CLAUDE.md ([#106](https://github.com/cgriffis46/Claude-iTransport/pull/106)): a "Future projects" list: our own firmware for the ISM43362
  module (its STM32F205 and BCM43362), and an FPGA I/Q radio leading to a
  Wi-Fi module of our own. Ideas only.

### 2026-12-14

#### Added

- itransport `hw/linux/rtos` (`linux_rtos`) ([#106](https://github.com/cgriffis46/Claude-iTransport/pull/106)): FreeRTOS's API and CMSIS-RTOS2
  on pthreads, so the MCU classes and drivers run unchanged on a Raspberry
  Pi or any Linux machine (the first step of the Pi as the central SCADA).
  A thread per task on every core, a lock per object, 1 ms ticks wrapping at
  32 bits, FreeRTOS V10.5.1's rules for stream and message buffers and event
  groups, mutex holders checked, threads gated until the kernel's start,
  `osKernelStart()` returning on SIGTERM, a bounded heap that zeroes what's
  freed, and stack high-water marks from `mincore()`. `linux_rtos_test` (276
  checks, also under ThreadSanitizer); iNetTransport's `xNet_test`,
  `xMqtt_test`, `xHttpClient_test` and `SocketNetDevice_test` built again on
  it (`*_linux`), clean under TSan; all of them also cross-compiled for
  aarch64 and run under qemu. Not run on a Pi. `README.md` beside it says
  what differs from an MCU (priorities ignored, critical sections, ending
  another thread).

- ([#106](https://github.com/cgriffis46/Claude-iTransport/pull/106)) iNetTransport `eswifi::Ism43362` counts the module's "Accepted" messages by
  where they came: in MR's answer (`stats().acceptsInMr`) or ahead of another
  command's answer (`acceptsAhead`), and hands the messages taken off an
  answer's front to `Param::answerTap` (`Answer::msg`, never for C2/A2). On
  the board (2026-12-14) no P? followed an "Accepted" (`peerOnAccept` 0 after
  111 P?s): every accept waited for the 2 s backstop, so a web page updated
  every 2 s. These show where the module's "Accepted" goes. `Ism43362_test`:
  every Accepted counted once, two in one MR, the tap's matching the count, a
  500 ms backstop (each client seen within 446 ms, 92 P?s a minute against the
  old 170); 3 deliberate breaks caught. Not yet run on the board.

#### Fixed

- ([#106](https://github.com/cgriffis46/Claude-iTransport/pull/106)) iNetTransport `eswifi::Ism43362` polls the module with P? about a sixth
  as often while its web server listens. Every module hang in the
  B-L475E-IOT01A's reset logs outside the access point (16, 2026-12-08 to
  12-14) was a P? left unanswered, never an MR or an R0, which went as often
  or more. While a server listens the driver now reads MR every 250 ms and
  sends P? only when the module says "[TCP SVR] Accepted" for that port, or
  2 s after the last P? (`Param::peerBackstopMs`; 0 is the old P? every
  250 ms). An "Accepted" read while the socket served a connection sends a
  P? as soon as it listens again. `stats().peerPolls` and `peerOnAccept`
  count them. In `Ism43362_test`'s minute of browsers: 31 P?s instead of
  170, each connection seen within about 250 ms, and within the backstop on
  a module that never says "Accepted". 7 deliberate breaks, 6 caught (the
  7th has no effect a test can see). That P? is what hangs is an inference
  from the logs; not yet run on the board.

- ([#106](https://github.com/cgriffis46/Claude-iTransport/pull/106)) iNetTransport `SocketNetDevice` closed a listening socket at once instead
  of after `listenLingerMs` (2 s): its idle time was kept as `nowMs | 1`, a
  millisecond ahead for an even `nowMs`, so a second poll in the same
  millisecond read the difference as 0xFFFFFFFF. A connection arriving then
  was refused. Seen as `SocketNetDevice_test_linux` failing about one run in
  20 (`xHttpClient`'s GET right after the server's three slow requests); the
  stub's coarse time never polled twice in a millisecond. On lwIP (the F207)
  or a Pi, polled as often, the same. A flag now marks the idle time; a new
  check polls twice in one millisecond (fails with the old code). 150 runs
  of `SocketNetDevice_test_linux` in a row passed after.

- iNetTransport test `SimDnsServer::silent` is atomic ([#106](https://github.com/cgriffis46/Claude-iTransport/pull/106)): the test thread set
  it while the simulated W5500's thread read it (ThreadSanitizer).

- iNetTransport `eswifi::Ism43362` ([#106](https://github.com/cgriffis46/Claude-iTransport/pull/106)): the web server never came back after a
  rejoin without a module reset. On the B-L475E-IOT01A (up 27.7 h) a CS
  misread led to C0 "Already connected!", CD and C0, and from then on the
  module refused every server start (P5=1 for the UDP responder, P5=11 for
  the web server) with "[TCP  RC] Already Connected"; the P5=0 the driver
  sent between them didn't clear it. Two such refusals in a row now reset
  the module (`Param::staleStartResets`, `stats().staleResets`, reported to
  `faultTap`), which does clear it. `SimIsm43362::rejoinStaleSockets`
  models the board's behaviour; `Ism43362_test` replays the board's log.

#### Added

- iNetTransport `tools/web_load.py` ([#106](https://github.com/cgriffis46/Claude-iTransport/pull/106)): several web clients at once against a
  board's HMI server, as the page's Live mode asks (all the tags each
  second, one connection a request, 4 s timeout, page reloads, optional
  bursts of connections), with a report line every 10 s (answers, failures
  by kind, latency, the board's own web and heap figures) and DOWN/BACK
  when the board stops answering and comes back. For the B-L475E-IOT01A's
  freeze after about 20 hours with a phone and a PC on the page.
  `web_load_selftest` runs it against a local stand-in that freezes.

### 2026-12-13

#### Added

- iDisplay `xShell` ([#105](https://github.com/cgriffis46/Claude-iTransport/pull/105)): user programs at the serial console (`setPrograms()`,
  `iPrograms`): `prog list`, `prog status`, `prog run <name>`, `prog stop`,
  `prog put <name> <bytes> <crc32>` (base64 lines, each acknowledged, saved
  only if the length and CRC-32 match; Ctrl-C or 30 s idle cancels) and
  `prog rm`, by role (viewer, operator, admin). `XSHELL_RX_BYTES` sets the
  receive ring (64 by default). `terminal/tools/prog_upload.py` compiles,
  uploads and runs a program over a serial port; the password is asked for
  and never stored or printed. `shell_auth_test` 190 checks;
  `prog_upload_test` runs the tool against the shell on a pty.
- iMicroPython ([#105](https://github.com/cgriffis46/Claude-iTransport/pull/105)): `xMpThread` (the program's CMSIS-RTOS2 thread: start and
  stop from any thread, a stop never lost, the program's file closed once
  loaded so it can be replaced while running, an idle check-in for a
  watchdog), `iProgramStore` and `LittleFsProgramStore` (uploads committed
  by rename: a power cut keeps the old program), `ProgramConsole` (the
  `prog` commands' side). Programs load from a stream. `upy_thread_test`
  (65) and `upy_lfs_test` (42), ASan/UBSan and TSan clean; 12 deliberate
  breaks caught. Not run on a chip or a real RTOS.

#### Fixed

- `upy::Runner`'s stats ([#105](https://github.com/cgriffis46/Claude-iTransport/pull/105)) (reads, writes, refused, heap) carried over from the
  previous run; they are per run now.

#### Changed

- `xShell` commands take up to five words (was four) ([#105](https://github.com/cgriffis46/Claude-iTransport/pull/105)).

### 2026-12-12

#### Added

- `iMicroPython` ([#105](https://github.com/cgriffis46/Claude-iTransport/pull/105)): MicroPython v1.24.1's embed port as the PLC's interpreter.
  User programs are precompiled with mpy-cross 1.24.1 and run by `upy::Runner`
  in the caller's thread on a heap of their own; the `plc` module reaches the
  tags through `idisplay::iTagSource` (`Tag`, `get`, `set`, `read`, `write`,
  `cycle`, `sleep_ms`, `ticks_ms`, `ticks_diff`); a stop that Python can't
  catch; passes over a budget counted and logged; every write audited.
  MicroPython's `.mpy` loader looped for ever on a cut-short file: programs
  load through a reader of our own that raises instead. `upy_test` (97
  checks, ASan/UBSan and TSan clean, 9 deliberate breaks caught); not run on
  a chip.

### 2026-12-09

#### Added

- `Ism43362_test` ([#104](https://github.com/cgriffis46/Claude-iTransport/pull/104)) checks A0's answer exactly as the board gave it after its
  setup page joined a network (2026-12-08): a phone's `[SOMA][AP DHCP]
  Assigned ...[EOMA]` ahead of the `[JOIN   ]` line (`SimIsm43362::pageJoin()`
  takes a prefix). The driver already read it right: the network wasn't
  stored on the board because of the bring-up's own thread (fixed in
  STM32_L475_Examples).
- `SimIsm43362::pageJoinFails()` ([#104](https://github.com/cgriffis46/Claude-iTransport/pull/104)) and a test of the board's run with a wrong
  passphrase picked on A0's page (2026-12-09): A0 answers ERROR, the driver
  starts the access point and A0 again after `rejoinMs`, the next pick joins
  and is provisioned once. The driver needed no change.

### 2026-12-08

#### Added

- The ISM43362 takes a network picked on the module's own setup page ([#104](https://github.com/cgriffis46/Claude-iTransport/pull/104)): when
  `A0` answers with a "[JOIN   ]" line for an SSID other than the access
  point's (on the board, 2026-12-08, the module joined the network picked on
  its page and answered in C0's form; Inventek's manual shows "[JOIN ] SSID"
  and "[DHCP ] ip": both are read), the driver is a station on that network,
  reads `C?` and hands the SSID, passphrase and security to
  `Param::provisioned`, then polls and rejoins that network as after any
  join (C1/C2/C0, never the access point again). Before, it took the answer
  for the access point coming up: no link checks, nothing to store.
  `stats().provisioned`. `SimIsm43362::pageJoin()`. Checked: `Ism43362_test`
  605 (both answer forms, commas in the SSID and passphrase, a minute of
  waiting, the link lost and rejoined; ST's assumption, A0 answering at once
  with the access point's own line, still the access point); 5 deliberate
  breaks caught; 46 tests. Not run on the board.

- `eswifi::Param::apStartTimeoutMs` (20 s, as before) ([#104](https://github.com/cgriffis46/Claude-iTransport/pull/104)): how long the
  ISM43362's `AD` or `A0` may go unanswered before the module is reset.
  Inventek's AT command manual (DOC-UM-20035-4.3, v4.4, the owner's copy)
  says `A0` blocks: the module runs its own setup page (access point, DHCP,
  DNS and a web server) and answers only once a network is picked there
  ("[JOIN ] SSID", "[DHCP ] address", OK) or a ctrl-q (0x11) ends it. That is
  why it never answered on the board in 20 s; with minutes allowed, the page
  can be tried. The manual also says `AD` runs a "CSO" web server of the
  module's own, which on the board answered port 80 with a 404 while our
  server listened there. Checked: `Ism43362_test` (574; with 120 s no reset
  at 100 s, a reset by 130 s; the timeout put back to `joinTimeoutMs` is
  caught), 46 tests. Not run on the board.

#### Fixed

- `xWifi::accessPoint()` follows the device at each LinkUp ([#104](https://github.com/cgriffis46/Claude-iTransport/pull/104)): it stayed true
  after the ISM43362's own setup page (`A0`) joined a network, so the
  B-L475E-IOT01A bring-up said "access point up" at the station's address
  (the owner's log, 2026-12-08). `xNet_test` checks a device that comes up
  as a station when asked for its access point (the check fails without the
  fix). Not run on the board.

- ISM43362 access point ([#104](https://github.com/cgriffis46/Claude-iTransport/pull/104)): started on a freshly reset module when the module
  has joined a network or run a socket since its last reset (before: `CD`,
  then the access point). On the B-L475E-IOT01A, after `CD` from a network
  where the web server and UDP echo had run, the access point came up but
  every `P5=1`/`P5=11` on it answered "[TCP  RC] Already Connected" and
  `P5=0` didn't clear it, so nothing listened. `SimIsm43362` refuses the
  same way (`apStaleSockets`, on by default; off in `Ism43362Ref_test`,
  whose ST flow has no reset there). `Ism43362_test` 572 checks; with the
  reset taken out, 6 of them fail as the board did. Not run on the board.

- ISM43362 access point ([#104](https://github.com/cgriffis46/Claude-iTransport/pull/104)): started with Zephyr's `Z6=<address>` and `AD`
  (`Param::apStart`, default `AD`; `apAddress` 192.168.10.1) instead of
  ST's `A0`. On the B-L475E-IOT01A (firmware C3.5.2.7) `A0` brought the
  access point up, and a laptop joined it, but never answered: READY stayed
  low for 20 s, the driver reset the module, started it again, and so on (8
  resets in 5 minutes). ST's `A0` is still there (`ApStart::A0`).
  `SimIsm43362` takes `Z6`/`AD` and can leave `A0` unanswered as the board
  did (`a0Silent`); `Ism43362_test` 560 checks (545 before). Whether `AD`
  answers on the module is not known yet.

#### Added

- `xWifi::startAccessPoint()` and `accessPoint()` ([#104](https://github.com/cgriffis46/Claude-iTransport/pull/104)): the device's access point
  through the interface's thread, waiting for the link (or a refusal, at
  once); `join()`/`leave()` end it. xWifi's copy of a passphrase is wiped
  once the device has taken it. iDisplay's `iWifiSetup::startAccessPoint()`
  (default none), `xWifiStatus::accessPoint`, and the shell's `wifi ap`
  (admin: the access point's name and password shown) with the status line
  for it. `xNet_test` and `shell_auth_test` (145 checks, 139 before) cover
  them. For the B-L475E-IOT01A bring-up's access point test (in
  STM32_L475_Examples); not run on a board.

- ISM43362 access point and UDP responder ([#104](https://github.com/cgriffis46/Claude-iTransport/pull/104)) (for the captive portal):
  `iWifiDevice::startAccessPoint()`/`accessPoint()`, and in
  `eswifi::Ism43362` ST's `ES_WIFI_ActivateAP` sequence (AS, A1, A2, AC,
  AT, A0; the address from A0's "[JOIN   ]" line; no CS/CR on the AP;
  phones' "[AP DHCP]" messages counted; A2's passphrase kept out of every
  tap) and `Param::responder`, an `iUdpResponder` (for `CaptiveDns`) on
  socket 3 as a module UDP server (P1=1, P2, P5=1; R1/R2/R0, MR, P? for the
  sender, P4/P3/S2/S3 for the reply), restarted after errors and lost links
  with P5=0 first. `SimIsm43362` models the AP, phones joining and UDP
  servers. `Ism43362_test` 545 checks (446 before), `Ism43362Ref_test` 59
  (ST's ActivateAP, WaitAPStateChange, ReceiveDataFrom and SendDataTo on the
  same simulator), 10 deliberate breaks caught. Not run on a module: the
  answers, the P? field holding the sender and whether P3/P4 redirect a UDP
  server's S3 are from ST's and Zephyr's code, not Inventek's reference.

- `iNetTransport/examples/b_l475e_iot01a_st_trace` ([#100](https://github.com/cgriffis46/Claude-iTransport/pull/100)): ST's own WiFi_HTTP_Server
  for the B-L475E-IOT01A, built from the STM32CubeL4 package unchanged, with
  every ISM43362 command and answer traced on USART1 (time, how long the
  answer took, its bytes) through `-Wl,--wrap` on es_wifi_io.c's
  `SPI_WIFI_SendData`/`ReceiveData`, `__io_putchar` and `WIFI_Connect` (the
  network from the bring-up's `wifi_secrets.h`; C2's passphrase and C?'s
  answer never written). The reference to compare `eswifi::Ism43362` with on
  the same module. Built here (36 KB of flash, the 8 KB ring in SRAM2, no
  warnings in `trace.c`); not run on the board.
- B-L475E-IOT01A bring-up ([#100](https://github.com/cgriffis46/Claude-iTransport/pull/100)): the ISM43362's reset reports kept on the QSPI
  flash (`ResetLog`, `Core/Src/resetlog.cpp`): each report (its time, the
  commands answered before the one that stuck, the reset line) is appended
  to `/log/wifiNNNN.txt`, 32 KB a file, the newest two kept, so it outlives
  the console's 32 lines and a restart. Written by the bring-up thread, not
  the Wi-Fi thread; one waits at a time (more are dropped and counted).
  Listed on `/logs` and `/api/logs` after the CSV files and downloadable;
  the stats line names the file. `BringupWeb_test` 78 checks, 3 deliberate
  breaks caught. 1 KB of SRAM1 (73.2 KB of 96 with the console). Not run
  on the board.

- B-L475E-IOT01A bring-up ([#100](https://github.com/cgriffis46/Claude-iTransport/pull/100)): each `[wifi] reset:` line is preceded by the
  last 8 commands answered (`[wifi]   before: <s.ms> <cmd> OK|ERROR|-
  <body>`; bodies for the socket commands only, as C?'s carries the
  passphrase and R0's the data). On the board (2026-12-08) a P? went
  unanswered for 10 s with READY low and no rise: the module froze, rather
  than the driver missing an edge. What came before it is the clue.

- `eswifi::Param::slowAnswerMs` ([#100](https://github.com/cgriffis46/Claude-iTransport/pull/100)): an answer later than it, but in time, goes
  to `faultTap` with `Fault::reset` false. `Fault` also carries READY's
  level and its rises since the command, to tell a module still busy (READY
  low, no rise) from a missed edge (READY high, no rise). The B-L475E-IOT01A
  bring-up logs `[wifi] slow: <cmd> answered after N ms` (over 1 s) and adds
  `(READY high|low, rose N)` to each reset line. `Ism43362_test` 436 checks.

- `eswifi::Ism43362` ([#100](https://github.com/cgriffis46/Claude-iTransport/pull/100)): after a lost link without a module reset (a CS that
  reads 0, C0's "Already connected!" and CD), or after a server start the
  module refuses, the next socket set-up sends one `P5=0` first, for a
  server the module may have kept and the driver forgot. On the board
  (2026-12-08), after a rejoin with no reset, the web server took no more
  connections while Wi-Fi errors rose about 280 a minute, about one every
  200 ms (xHttpServer's re-listen). That a kept server causes it is a guess:
  the repeated line wasn't in the log. Since `P5=0` stopped every socket's
  server on the board, the other server sockets are failed with it and
  listen again. `Stats::cleanups` counts them. `SimIsm43362::leavesServers`
  (made up: CD and a lost network leave a server that takes nothing) and
  `plantServer()`. `Ism43362_test` 429 checks, 5 deliberate breaks caught.
- B-L475E-IOT01A bring-up ([#100](https://github.com/cgriffis46/Claude-iTransport/pull/100)): the Wi-Fi answer log's repeat count names the
  line, as `[wifi] (N more) <line>`, since the first copy scrolls out of the
  console's 32-line log. The stats line shows `cleanups`.

- `eswifi::Param::faultTap` ([#100](https://github.com/cgriffis46/Claude-iTransport/pull/100)): each time a command fails and the ISM43362 is
  reset, the command (C2's passphrase cut off), the step it stuck at (READY
  before writing, writing, the answer, reading it), whether it timed out and
  after how long. The B-L475E-IOT01A bring-up logs it as `[wifi] reset: ...`:
  the board reset the module 6 times in 17 minutes (2026-12-08) without
  saying which command. `SimIsm43362::hangOn`; `Ism43362_test` 397 checks.

- B-L475E-IOT01A bring-up ([#99](https://github.com/cgriffis46/Claude-iTransport/pull/99)): `b_l475e_iot01a_bringup.launch`, STM32CubeIDE's
  debug configuration (ST-LINK, SWD, connect under reset), committed so it
  isn't lost with the working copy; made from the L432 bring-up's.

#### Changed

- B-L475E-IOT01A bring-up ([#100](https://github.com/cgriffis46/Claude-iTransport/pull/100)): `WIFI_CMD_TIMEOUT_MS` is 3 s (was 10 s): the
  module that didn't answer was frozen, not slow, so a shorter wait only
  recovers sooner.

- B-L475E-IOT01A bring-up ([#100](https://github.com/cgriffis46/Claude-iTransport/pull/100)): `WIFI_CMD_TIMEOUT_MS` (10000) for the
  ISM43362's answers; the driver's default stays 2000. On the board
  (2026-12-08) every reset was `P?` unanswered after 2 s, at 28, 115 and
  123 s of one run, and each reset dropped every connection for about 4 s.
  ST's driver waits up to 65.5 s (`ES_WIFI_TIMEOUT` 0xFFFF in
  es_wifi_conf_template.h). Whether the module answers late or never is
  what the new slow and READY lines will show.

- B-L475E-IOT01A bring-up ([#99](https://github.com/cgriffis46/Claude-iTransport/pull/99)): `WIFI_SOCKET_TAP` defaults to 0 now that the web
  page loads and updates on the board, from a PC and a phone (2026-12-08);
  set it to 1 to log the module's socket answers again. `WEB_PORT`'s comment
  no longer says port 80 doesn't work.

- B-L475E-IOT01A bring-up ([#99](https://github.com/cgriffis46/Claude-iTransport/pull/99)): `WEB_CLIENTS` 1. The ISM43362 refused a second
  server on the web's port ("[TCP SVR] Could not create TCP socket") while
  one held it, so the second slot only retried a refused listen every
  200 ms. The Wi-Fi answer log counts a repeated line instead of logging it.
- B-L475E-IOT01A bring-up ([#99](https://github.com/cgriffis46/Claude-iTransport/pull/99)): `WIFI_SOCKET_TAP` (on) logs the ISM43362's answers
  to the socket commands (P0..P8, and the polled P? and MR when they change;
  the first 60), to see why the web server's listen takes no connection.
- B-L475E-IOT01A bring-up ([#99](https://github.com/cgriffis46/Claude-iTransport/pull/99)): `WEB_PORT` (default 80) sets the web HMI's port,
  and the log's URLs carry it. On the board the module took the listen on
  port 80 but answered no connection there, with or without echo on port 7.
- B-L475E-IOT01A bring-up ([#99](https://github.com/cgriffis46/Claude-iTransport/pull/99)): `WIFI_ECHO_CLIENTS` 0 turns the echo service off,
  to see on the board whether the ISM43362 serves one TCP server at a time
  (port 7 accepted, port 80 never did).

#### Removed

- STM32CubeIDE's build output ([#103](https://github.com/cgriffis46/Claude-iTransport/pull/103)) for the B-L475E-IOT01A bring-up (`Debug/`,
  `build/`: object files, the map, the .elf/.bin/.hex), committed by mistake
  after the bring-up moved to STM32_L475_Examples (no network or passphrase
  in them: checked). The top-level `.gitignore` now keeps out `Debug/`,
  `Release/`, `build/`, `build-*/`, `wifi_secrets.h` and `aws_secrets.h`
  everywhere (no tracked file is under such a folder).
- The B-L475E-IOT01A's examples ([#101](https://github.com/cgriffis46/Claude-iTransport/pull/101)) moved to their own repository,
  [cgriffis46/STM32_L475_Examples](https://github.com/cgriffis46/STM32_L475_Examples):
  `iNetTransport/examples/b_l475e_iot01a_bringup`,
  `iNetTransport/examples/b_l475e_iot01a_st_trace` and
  `iRadio/examples/stm32/l475_davis_iss`. That repository vendors the modules
  they use with its `sync_from_claude_itransport.sh`. `BringupWeb_test` stays
  in iNetTransport and builds the bring-up from a checkout of it next to this
  one, or `-DL475_EXAMPLES_DIR` (skipped without one). Checked: iNetTransport's
  57 tests pass with the bring-up taken from the new repository; all three
  examples build there for the board.

#### Fixed

- ISM43362 ([#100](https://github.com/cgriffis46/Claude-iTransport/pull/100)): while a server listens, every `P?` is sent right after an `MR`,
  in the order ST's `ES_WIFI_WaitServerConnection` uses ("mandatory to
  flush MR async messages"; `Param::msgBeforePeer`, on by default). Before
  this, `MR` went once a second. On the board (2026-12-08), with the
  settle after `P5=10` in place, a `P?` about 1 s after `P5=10`, with no
  `MR` before it, still froze the module now and then (READY low, no rise;
  reset after 3 s). That an unread "Accepted" message causes the freeze is
  a guess. `SimIsm43362::peerFreezeWithMsg` models it (made up).
  `Ism43362_test` has 446 checks and fails without the change. Not run on
  the board.

- ISM43362 ([#100](https://github.com/cgriffis46/Claude-iTransport/pull/100)): nothing is sent to the module for `Param::releaseSettleMs`
  (300 ms) after a `P5=10`. On the board (firmware C3.5.2.7, 2026-12-08),
  with a phone's page open beside a desktop browser's, a `P?` sent 1 ms
  after `P5=10` was never answered (READY low, no rise) and the module was
  reset: twice, each time right after `P5=10`; one browser alone ran 12
  minutes without it. The 300 ms is a guess. `SimIsm43362::releaseFreezeMs`
  models it (made up), and `Ism43362_test`'s new check fails without the
  settle.

- iDisplay's HMI preview page in Live mode ([#100](https://github.com/cgriffis46/Claude-iTransport/pull/100)): one request at a time, each
  given up after `max(4 s, 3 x refreshMs)` ("no answer in N ms"), the next
  one period after the last ends. It started a fetch every period with no
  timeout: on the B-L475E-IOT01A (2026-12-08) the page stopped updating
  after the Wi-Fi module's resets, until it was reopened. The requests the
  device never answered took the browser's connections to it, and later
  ones queued behind them. `hmi_preview_ui_test.cjs` adds a device that
  stops answering for 4 s: the page says so, carries on, never has more
  than one request out. The old page never recovers. The bring-up rewrites
  its flash copy of the page at the next start.

- B-L475E-IOT01A web HMI ([#99](https://github.com/cgriffis46/Claude-iTransport/pull/99)): the page's Live values never updated. The page asks
  for all 32 tags at once, and their JSON (about 1.1 KB) didn't fit the 1 KB
  buffer, so every poll got a 500 (a handled answer, so the web stats showed
  no errors); asking for two tags by hand worked. The buffer is 2 KB
  (`kTagsJsonBytes` in `web.h`) and the client threads' stacks 5 KB.
  `BringupWeb_test` (59 checks) now sends the page's own request, every tag of
  its layout with a desktop browser's headers, and checks the whole list fits
  at its longest values; with the 1 KB buffer both checks fail.

- `eswifi::Ism43362` ([#99](https://github.com/cgriffis46/Claude-iTransport/pull/99)): servers as ST's code runs them. A server starts once
  with `P5=11`, each served connection ends with `P5=10` (the module goes on
  listening) and the next `listen()` on that socket and port sends nothing;
  `P5=0` only for a listen on another port, a `connect()` or closing a
  listen. On the B-L475E-IOT01A (2026-12-08) stopping the server with `P5=0`
  and starting it again with `P5=1` for every connection took no connection
  after the third start (the web page loaded three times, then never).
  `Param::keepListening = false` keeps the old way. `SimIsm43362` models the
  board's limit (`serverStarts`) and counts `releases`; `Ism43362_test` 390
  checks (a server kept across 12 clients, the old way stopping at 3), 4
  deliberate breaks caught. ST's `P5=11`/`P5=10` not yet run on the board.

- ISM43362 ([#99](https://github.com/cgriffis46/Claude-iTransport/pull/99)): a listening socket the module said "Accepted" for, whose P? then
  shows no peer (the connection went before it was seen), listens again
  (P5=0, P5=1; `Stats::relistens`). On the board the server ended with such
  a connection and port 80 stayed shut. `SimIsm43362::serverOneShot`;
  `Ism43362_test` 354.
- B-L475E-IOT01A bring-up ([#99](https://github.com/cgriffis46/Claude-iTransport/pull/99)): `WEB_REQUESTS_PER_CONNECTION` 1: each web
  connection closes after one request, so a browser's kept-alive connection
  no longer holds the only client slot (a second device couldn't open the
  page). The relistens are on the Wi-Fi stats line.

- ISM43362 ([#99](https://github.com/cgriffis46/Claude-iTransport/pull/99)): messages the module puts ahead of an answer
  ("[SOMA][TCP SVR] Accepted ip:port[EOMA]", waiting for MR) are taken off
  every answer but MR's, a scan's and R0's data, and looked at for
  "Accepted". On the board one came ahead of a P? answer and one ahead of a
  CS answer, which read as "not joined": the link was dropped and the
  rejoin answered "Already connected!". That answer now leaves (CD) and
  joins again. `SimIsm43362::messagesAhead`, `csZero`; `Ism43362_test` 361.

- ISM43362 ([#99](https://github.com/cgriffis46/Claude-iTransport/pull/99)): a socket's set-up stops only what that socket runs (P6=0 for a
  client, P5=0 for a server). On the board (firmware C3.5.2.7) the time
  client's P5=0 on another socket answered "[TCP TSK] Killed" and stopped
  the web server's listen, so the page never loaded. `SimIsm43362::stopsLikeBoard`
  models it; `Ism43362_test` 332.
- `eswifi::Ism43362` ([#99](https://github.com/cgriffis46/Claude-iTransport/pull/99)): `join()` with an empty SSID is ignored (and `xWifi::join()`
  refuses it): the board's module answered `C1=` with "ERROR: Insufficient
  Arguments" (the owner's log, 2026-12-08). The answer tap no longer passes the
  passphrase: C2's command is given as `C2=` and its answer's body left out
  (whether the module repeats it isn't known). The simulator answers an empty
  `C1=` as the module did, and `passErrorEcho` refuses C2 repeating it;
  `Ism43362_test` checks both (3 deliberate breaks caught). The bring-up treats
  an empty `WIFI_SSID` as none, no longer logs RSSI 0 at the join (CR isn't
  read yet then), and the web stats line is shorter, with the listens ended.
  Not run on the board.
- `xHttpServer` ([#98](https://github.com/cgriffis46/Claude-iTransport/pull/98)): the daemon spun when the interface ended its listen. On the
  B-L475E-IOT01A, `f` (forget) in `wifi setup` left the network, the ISM43362
  driver failed every socket, and `accept(500)` then returned false at once
  for ever: the web daemon (Normal) took the CPU from the console and the
  Wi-Fi set-up thread (BelowNormal) and the console froze mid-screen (the
  owner's report). An ended listen now goes back to listening after 200 ms
  (`Stats::listenEnded` counts them); `xClient::closed()` is new.
  `SimW5500::endListen()` ends a listen as the chip; `xHttp_test`'s new case
  measures the daemon's CPU time (about 3 s in 3 s before the fix, 0 ms
  after) and fails 6 checks without it. Not yet run on the board.
- `eswifi::Ism43362`'s scan, again ([#96](https://github.com/cgriffis46/Claude-iTransport/pull/96)): the line feed the module sends with each
  network isn't an answer of its own but comes first in the next network's
  answer (a line feed, "\r\n", then `[SOMA]...[EOMA]`), and the driver read
  only up to the first "\r\n": still "no networks found" on the board (the
  owner's log, 2026-12-08, with [#95](https://github.com/cgriffis46/Claude-iTransport/pull/95)'s build). Every line of an answer is now
  read. `SimIsm43362::somaScan` answers that way; `testScanSoma` fails without
  the fix. On the board afterwards `wifi scan` listed 13 named networks.
- `eswifi::Ism43362`'s scan on the real module ([#95](https://github.com/cgriffis46/Claude-iTransport/pull/95)): the B-L475E-IOT01A's ISM43362
  (the owner's log, 2026-12-08) wraps each network's line as
  `[SOMA]#001,...,2.4GHz,1[EOMA]` and answers a lone line feed to every other
  `MR`, so every line was skipped ("no networks found"). The wrapping is taken
  off, and a scan reads up to 200 answers (was 64: two a network now). The
  simulator answers that way with `somaScan`; `Ism43362_test` (`testScanSoma`:
  F0=2 and F0, 60 networks). The bring-up's scan log leaves out the line feeds.
- With the address fix below, the board showed its real address
  (192.168.4.156) and served the web HMI there.
- `eswifi::Ism43362` ([#94](https://github.com/cgriffis46/Claude-iTransport/pull/94)): the address, mask, gateway and DNS from `C?`. Fields
  counted from a fixed place at the end took DNS1 for the address on the
  B-L475E-IOT01A (the owner's, 2026-12-08: "1.1.1.1" reported once joined), so
  the real module's `C?` answer has more fields after DNS2 than ST's code
  reads. The address `C0` gave is now looked for from the end and mask,
  gateway and DNS1 taken from the fields after it; not found, `C0`'s address
  alone. `Ism43362_test` (288 checks) runs `C?` with two fewer to four more
  fields, an SSID and passphrase with commas and DNS1 apart from the gateway.
  The bring-up also logs `I?`'s and `C0`'s answers (not `C?`'s: it holds the
  passphrase).

#### Added
- `eswifi::Param::answerTap` (`Ism43362`, [#93](https://github.com/cgriffis46/Claude-iTransport/pull/93)): every answer from the module, with
  its command, body, result and whether it belongs to a scan, for a debug log
  (`Ism43362_test`'s new `testAnswerTap`). The B-L475E-IOT01A bring-up logs
  each ERROR with its command and each line of a scan's answers: on the board's
  first run (the owner's, 2026-12-08) the scan found no networks and about one
  command in twenty was answered ERROR, neither explained yet. With the console
  the stats lines now come every minute instead of every 10 s
  (`STATS_PERIOD_MS`): ten lines every 10 s had pushed everything else out of
  the console's 32-line `log` within half a minute.
- The B-L475E-IOT01A bring-up as an STM32CubeIDE project ([#92](https://github.com/cgriffis46/Claude-iTransport/pull/92)): `.project`,
  `.cproject` and `.settings/` in `iNetTransport/examples/b_l475e_iot01a_bringup`
  (a CubeIDE CMake project, the L432 bring-up's files with this project's
  name, MCU STM32L475VGTx and `cmake/arm-none-eabi.cmake`; no options, so no
  passphrase in them), imported with File > Import > Existing Projects. With
  no `-DLITTLEFS_DIR`, a `littlefs` clone next to the repository's folder is
  used if there is one; `-DLITTLEFS_DIR=OFF` builds without. Checked from the
  command line (xPack GCC 14): found and built (209 KB), OFF built (145 KB),
  and configured as CubeIDE calls CMake (`-B Debug`, the toolchain file by
  relative path). Not opened in CubeIDE.
- The B-L475E-IOT01A bring-up's console ([#90](https://github.com/cgriffis46/Claude-iTransport/pull/90)): logins and Wi-Fi set-up on the
  ST-LINK's serial port (`-DTERMINAL_SHELL`, on by default with LittleFS and
  the web HMI). `console.cpp` runs iDisplay's `xShell` on USART1 (now
  interrupt-driven) with iAuth's logins: the users in `/etc/users` on the
  QSPI flash (`LittleFsUserStore`), the first admin made at the terminal on
  a new board, salts from the L475's RNG. `wifisetup.cpp` is the shell's
  `iWifiSetup`: a thread that scans, joins and leaves through `xWifi`, the
  network kept in `/etc/wifi` (`LittleFsBlob`, `WifiSettings`) and joined at
  every start (the compiled `WIFI_SSID` only while nothing is stored; the
  AWS build joins the stored one too). The Wi-Fi passphrase is stored in the
  clear, since the module needs it. Once the shell runs, log lines go to a
  ring of the last 32 (`log [n]`) instead of the port. The services and the
  web server start when the link first has an address, so a board set up at
  the terminal brings them up when it joins. The console's storage (9.3 KB)
  is in SRAM2, in a new no-load section of the linker script; the heap is 72
  KB for its threads. 208 KB of flash, 93.8 KB of RAM plus 9.3 KB of SRAM2,
  no warnings (also built without LittleFS, without the web HMI and without
  the console). Not run on the board or in PuTTY with this firmware.

#### Changed
- The B-L475E-IOT01A bring-up's RAM ([#91](https://github.com/cgriffis46/Claude-iTransport/pull/91)): the large fixed objects and part of
  the FreeRTOS heap moved from SRAM1 to SRAM2. That is the Wi-Fi driver,
  LittleFS, the file store, the data log, the web server, the time client
  and the Wi-Fi set-up, 12.8 KB, now in `RAM2_BSS` (`Core/Inc/ram2.h`), a
  new `.ram2_bss` section.
  - The heap is now heap_5 (`Core/Src/memory.cpp`) in two regions: the rest
    of SRAM2 (at least `BRINGUP_HEAP_SRAM2`, 8 KB, checked when linking),
    then `configTOTAL_HEAP_SIZE - 8 KB` of SRAM1. Both are set up from
    `.preinit_array`, before any constructor.
  - With the console, SRAM1 use falls from 93.8 KB to 73.0 KB of 96 KB, and
    the heap is 73.9 KB (was 72 KB). The AWS build's SRAM1 falls from 94.4
    to 83.9 KB.
  - Built with FreeRTOS 10.3.1 and 10.6.2, with and without the console,
    LittleFS, the web HMI and AWS, with no new warnings. `BringupWeb_test`
    passes. Not run on the board.
- `LittleFsBlob` is an `iBlobStore`, so PLCTransport's `PlcRetainSaver` can
  keep retained tags in it as well as the user table and Wi-Fi settings.
  Its `Load` is now `iBlobStore::Load` (the same three values; callers
  that write `LittleFsBlob::Load::Ok` are unchanged), and each object gains
  a vtable pointer: the B-L475E-IOT01A bring-up grows by 8 bytes of RAM
  and 80 of flash. `BlobStore_test` runs it through the interface: bad
  paths, a folder at the path (Failed, not Missing), a power cut at every
  flash operation of a save, and the wear (0.143 erases a save for 200
  bytes, 1.036 for 600). ([#89](https://github.com/cgriffis46/Claude-iTransport/pull/89))

#### Fixed
- `xShell` ([#90](https://github.com/cgriffis46/Claude-iTransport/pull/90)): a format-truncation warning on ARM in the scan listing's "more"
  line (the buffer is now 12 bytes).

### 2026-12-07

#### Added
- Storage for PLCTransport's retained tags (`iNetTransport/storage`):
  - `iBlobStore` (load, save all or nothing, erase), with
    `NvRamBlobStore` (two slots with a sequence number and CRC-32C, the
    blob written before its header, read back after). On LittleFS it is
    `LittleFsBlob` (2026-12-08, below).
  - `iNvRam` and `SpiFram`, a driver for SPI FRAMs (Fujitsu MB85RS,
    Cypress FM25V): the size from the device ID, block protection cleared,
    write-enable checked before every write, every wait bounded.
  - `SimSpiFram` (test simulator) and `BlobStore_test` (71 checks: power
    cuts at every point of a FRAM save, and the QSPI flash's wear for a
    blob saved every 10 s).
  - The B-L475E-IOT01A bring-up doesn't use them yet: with the console its
    RAM is 97.7% full, and retained tags would take about 1.1 KB more.
    ([#89](https://github.com/cgriffis46/Claude-iTransport/pull/89))
- Wi-Fi on the serial terminal ([#90](https://github.com/cgriffis46/Claude-iTransport/pull/90)): `xShell::setWifi(iWifiSetup*)` (iDisplay's
  `terminal/inc/iWifiSetup.h`: a non-blocking scan, save, forget and status,
  implemented by the application) adds admin-only `wifi` commands (status,
  `scan`, `join <n>` from the scan, `join` with a typed SSID, `forget`) and
  `wifi setup`, a full screen in the terminal: the scan's networks picked
  with Up/Down and Enter, `t` to type an SSID, `r` to scan again, `f` to
  forget, Esc or Ctrl-C back to the prompt. Passwords are echoed as stars,
  checked by WPA2's rule (8..63 printable or 64 hex digits; empty for an
  open network), handed to the setup and wiped from the shell. The screen
  redraws on each key and when the status changes; idle logout closes it.
  `shell_auth_test` (now 139 checks, ASan/UBSan clean), 13 deliberate
  breaks caught. Not run in PuTTY.
- A Wi-Fi scan for the B-L475E-IOT01A's ISM43362 ([#90](https://github.com/cgriffis46/Claude-iTransport/pull/90)): `iWifiDevice::scan()`
  (`WifiNetwork`: SSID, BSSID, RSSI, channel, `WifiSecurity`) answered
  through `iNetDeviceHost::scanned()`, and `xWifi::scan(out, max,
  timeoutMs)`. `eswifi::Ism43362` follows ST's `ES_WIFI_ListAccessPoints`:
  firmware 3.5.2.5 and later `F0=2` then `MR` a network at a time (`scanMode`
  to force either), older `F0` in one answer, read whole even when it's
  longer than the buffer. The fields after the SSID are taken from the end
  of each line, so an SSID with commas or quotes is read whole; hidden
  networks are left out; strongest first. The scan holds the module from its
  first command to its last; one asked during a join waits for it.
  `SimIsm43362` answers both ways; `Ism43362_test` (now 259 checks) and
  `Ism43362Ref_test` (48, ST's `ES_WIFI_ListAccessPoints` in both modes on
  the same simulator); `xNet_test` covers `xWifi::scan()` (copied results,
  -1 refused or timed out, a late answer not taken by the next scan). 8
  deliberate breaks caught. About 1.2 KB of code (M4F, -Os). The `F0=2`/`MR`
  answer's exact text, timings and how WPA3 is named are inferred from ST's
  code (Inventek's manual not read); not run on a module.
- `LittleFsBlob` (`iNetTransport/storage`, [#90](https://github.com/cgriffis46/Claude-iTransport/pull/90)): one small file on LittleFS
  saved whole: a 12 byte header (length, CRC-32) and the data written to
  `<path>.new`, then renamed over the old file (atomic in LittleFS). `load()`
  is Missing only when no file is there; anything unreadable is Failed.
  `LittleFsUserStore.h` keeps iAuth's user table in one (`/etc/users`), and
  `WifiSettings` (`iNetTransport/inc`) is the stored network (SSID,
  passphrase, auto-join; WPA2's passphrase rules), kept the same way. The
  passphrase is stored in the clear: the module needs it to join.
  `LittleFsBlob_test` (75 checks) on the simulated MX25R6435F: damaged
  files, paths, a full file system, a power cut at every program and erase
  of a save (the old file or the new one, never Failed), the user table
  through `loadUsers()`/`saveUsers()`. 11 deliberate breaks caught.
- `WebAuth` on the device's shared user table ([#88](https://github.com/cgriffis46/Claude-iTransport/pull/88); `Config::table`,
  `Config::tableLock`, `Config::checkStep`): the web server logs in against
  iAuth's `auth::UserTable`, the one the serial terminal's `xShell` uses, so
  a user made or changed at the terminal works on both. `setUsers()` is
  refused in this mode (the table is the only source). The PBKDF2 hash runs
  a step at a time with no lock held, so logins don't wait on each other or
  on the terminal. Sessions follow the table: a user removed or given a new
  password loses their sessions at their next request; a new role applies
  at once; a user added back with the same hash doesn't revive an ended
  session. Failure counts are cleared when the table changes, and a login
  only charges or clears the count of the user it was checked against, found
  by name in the current table. A password changed while being checked
  answers 401 "users changed: log in again". The lock order is WebAuth's,
  then the table's. Without a table, WebAuth behaves as before (`WebUser`
  and `Config::verify`). `inet_http` links iAuth; `http/CMakeLists.txt`
  finds it (`IAUTH_DIR`, default `../../iAuth`), so PLCTransport, which adds
  that folder alone, gets it too. `WebAuthTable_test` (32 checks; TSan,
  ASan and UBSan clean): logins, sessions following the table, the lockout,
  changes during a check with another login on another thread in between, the
  lock order, and 6 threads logging in while another changes the table. 12
  deliberate breaks, 11 caught (the one not caught: the re-check between the
  hash's end and the count, which only matters if another login lands in that
  window, and no hook reaches it). 4.4 KB of code (3.5 KB before) and 2580
  bytes a `WebAuth` (2212 before: a session holds its user's name), M4F
  gnu++14 -Os. PLCTransport (9 tests) and safeTransport (27) pass against it.
  Not run on a board.
- `iAuth/`, a new module ([#87](https://github.com/cgriffis46/Claude-iTransport/pull/87)): users and passwords for a device's ways in, to be
  shared by the serial terminal (`xShell`) and the web server (`WebAuth`), so
  one admin works on both. Platform-free: no RTOS, no heap, no mbedTLS
  (iRadio's SHA-256). It is the first part of a terminal login, with a first
  admin made at the terminal on a new device and Wi-Fi set up over PuTTY.
  - `Pbkdf2`: PBKDF2-HMAC-SHA256 (one 32 byte block), worked a few
    iterations at a time so the slow hash never holds up a thread.
  - `UserTable`: up to 16 users with roles (Viewer, Operator, Admin, as
    WebAuth's), unique valid names, and the last admin never removed or
    demoted. One stored blob ("AUTH", version 1, 85 bytes a user, an 8 byte
    SHA-256 check) taken whole or refused.
  - `makeUser()`/`UserMaker`: a fresh salt from a hardware RNG and the hash,
    the same entry iNetTransport's `tools/web_user.py` makes.
  - `PasswordCheck`: a login a step at a time. An unknown name costs as much
    as a wrong password, the hash is compared in constant time, and a table
    changed mid-check is a refusal.
  - `Lockout`: after 3 wrong passwords, 30 s, doubling to 15 minutes.
  - `iUserStore`: load (Ok, Missing, or Failed, which is never taken as "no
    users"), save, erase.

  `auth_test` (152 checks, ASan and UBSan) uses RFC 7914's PBKDF2-HMAC-SHA256
  vector and values from Python's hashlib. 9 deliberate breaks were caught.
  It compiles for Cortex-M4F, gnu++14 -Os, with no warnings (5.0 KB of code).
  `loadUsers()`/`saveUsers()` load and save the table through a scratch
  buffer (wiped after); a corrupt or unreadable store leaves the table empty,
  never half loaded.
- Logins on the serial terminal ([#87](https://github.com/cgriffis46/Claude-iTransport/pull/87); `xShell::setAuth()`, iDisplay's
  `idisplay_terminal`, which now links iAuth through `IAUTH_DIR`). With
  logins on, nothing runs until a user logs in, and the role replaces the
  PINs: a viewer reads (help, tags, get, log), an operator also sets fields
  with no level or the operator's, an admin also the engineer's fields and
  manages users (`user list`, `user add <name> <role>`, `user del <name>`,
  `user passwd <name>`). Everyone has `whoami`, `passwd` (the current password
  first) and `logout`.
  - A new device (nothing stored) asks at the terminal for its first admin's
    name and password, typed twice: there is no password in the firmware. A
    store that can't be read, or one with no users, refuses every login and
    never offers that setup.
  - Passwords are echoed as stars and wiped from the line, the receive ring
    and the shell's buffers once used; only PBKDF2 hashes are kept.
  - The hashing runs a few hundred iterations a `poll()`, so the shell's
    thread never stalls; typing waits in the ring meanwhile.
  - 3 wrong passwords lock logins out (30 s, doubling); 10 minutes without a
    line logs out; a user removed while logged in is logged out at their next
    command.
  - Every change is saved at once; if the store refuses, the table is loaded
    back from it. An optional lock guards the table for the web server to
    share it later.

  `shell_auth_test` (78 checks, also under ASan and UBSan; 14 deliberate
  breaks caught) and `auth_test` (163) pass, with `shell_test` and the rest
  of iDisplay's tests at `ITRANSPORT_DEBUG` 0 and 3. Compiled for
  Cortex-M4F (gnu++14 -Os) with no warnings: the logins add 3.3 KB of code
  plus iAuth, and the shell grows from 968 to 1976 bytes of RAM. Not run on
  a board or in PuTTY yet; STM32_Static_Lib_Src's iDisplay projects will
  need iAuth's sources at their next sync.
- A data log on the B-L475E-IOT01A's QSPI flash
  (`iNetTransport/examples/b_l475e_iot01a_bringup`): the board's HTS221 and
  LPS22HB on I2C2, the time from an HTTP Date header, and a record a minute
  in a CSV file a day, listed and downloaded from the board's web server.
  - `CsvDayLog` (`iNetTransport/storage`): records wait in RAM and go 10 to an
    append (or after 10 minutes) into `<dir>/YYYYMMDD.csv`, or into
    `bNNNNN.csv` for the start's records made before the time was known. The
    header is `utc,boot,uptime_s,<columns>`; NAN is an empty field. When the
    free space falls under a minimum, the oldest files go: other starts'
    undated files first, then the oldest days, never the file being written.
    Nothing is allocated.
  - `iLogStore` (append, list, remove, space), implemented by
    `HttpLittleFsFiles`. An append is all or nothing (LittleFS v2.9 commits
    no file whose write failed). An append to a file open for a download
    answers Busy and is retried. A full file system answers NoSpace, even
    when a folder can't be made.
  - `httpdate` (`iNetTransport/http`, `HttpDate.h`): HTTP's three date forms
    parsed (IMF-fixdate, RFC 850, asctime), an IMF-fixdate written, and
    Hinnant's civil-date arithmetic, 1970 to 2106.
  - `HttpFiles`: `.csv` is served as `text/csv`.
  - In the bring-up:
    - `clock.cpp`: the RTC on the LSE, set by a thread that GETs `TIME_URL`
      (Google's `generate_204` by default) with `xHttpClient` every 6 hours.
    - `sensors.cpp`: isensor's `hts221` and `lps35hw` on
      `Stm32HalI2CTransport`, in one thread.
    - `datalog.cpp`: the log in `/www/log`, 9 columns.
    - `web.cpp`: `GET /logs` (a page) and `/api/logs` (JSON) list the files,
      newest first, 40 at most; each downloads from `/log/<name>`.
    - Two new HMI screens (sensors, data log) and their tags.
    - The bring-up thread's unused stack and the time, sensors and log on the
      stats line.
    - The heap grows to 68 KB (80 KB in the AWS build, which has the time and
      sensors but no log).
    - Sizes: 176 KB of flash and 90.2 KB of RAM.
  - A browser setting the time was considered and left out: it would be an
    unauthenticated write over plain HTTP.
  - `lps22hb_ref_test` (isensor, `-DLPS22HB_REF_DIR=<ST's lps22hb-pid>`): ST's
    LPS22HB driver and `lps35hw` on the same simulated chip. The LPS22HB needs
    no driver of its own.
  - Tests:
    - `HttpDate_test`: every day from 1970 to 2106 against timegm and
      strftime, plus 200,000 random seconds in each form.
    - `CsvDayLog_test`: in RAM and on LittleFS on the simulated MX25R6435F,
      including a full file system and a power cut at every flash operation
      of an append.
    - `BringupWeb_test` (57 checks, was 40): the log's routes and a file
      `CsvDayLog` wrote, downloaded with curl.
    - 20 deliberate breaks caught (HttpDate 6, the log and its store 10, the
      web routes 4).
  - Not run on the board. ([#84](https://github.com/cgriffis46/Claude-iTransport/pull/84))
- The B-L475E-IOT01A bring-up's web HMI
  (`iNetTransport/examples/b_l475e_iot01a_bringup`, `Core/Src/web.cpp`):
  iDisplay's HMI page for a new panel, `hmi/bringup.json` (the board's uptime
  and heap, the Wi-Fi's link, RSSI and traffic, the flash's start count and
  use, the web server's counters), served by `xHttpServer` on port 80 over the
  ISM43362.
  - The page is made at build time by `hmi_gen.py` and embedded with a gzipped
    copy by the new `tools/embed_pages.py`.
  - At each start the pages are written to LittleFS on the QSPI flash
    (`/www`) where they differ from the firmware's, read back and compared;
    if one can't be written, the firmware's copy is served that run.
  - `GET /` redirects to `/hmi.html#live`. `GET /api/tags?names=` answers
    with `idisplay::writeTagsJson()` over an `xTagTable` of values the
    bring-up thread copies every half second. Everything else comes from the
    flash, then the firmware.
  - Plain HTTP and read only, two clients. The echo service drops to one
    client (the module has four sockets) and the heap grows to 64 KB.
  - CMake's `WEB_HMI` (on by default; needs Python 3) controls it. The AWS
    build has no web HMI.
  - LittleFS now has an osMutex lock, since the web server's threads use it
    too.
  - Sizes: 141 KB of flash and 79.0 KB of RAM with LittleFS.
  - `BringupWeb_test` runs `web.cpp` with the real generated page over
    LittleFS on the simulated MX25R6435F and real sockets, with curl, and
    checks that every tag the JSON reads is in `bringup.cpp`'s table.
    10 deliberate breaks were caught.
  - Not run on the board. ([#83](https://github.com/cgriffis46/Claude-iTransport/pull/83))
- `QspiNorFlash` (`iNetTransport/storage`): a NOR flash on a quad SPI
  controller, for the B-L475E-IOT01A's Macronix MX25R6435F (8 MB). It is
  platform-free, on the new `iQspiBus` (command, read, write, and the
  controller's automatic status poll). `begin()` does the following:
  - wakes the chip (a NOP), resets it (66h/99h) and reads its JEDEC ID;
  - clears block protection, sets QE and the high-performance bit, writing
    them only when they differ and checking them afterwards;
  - then moves the bus to its fast clock.
  Reads use EBh (1-4-4, mode byte 0xAA, 4 dummy cycles) in 4 KB pieces;
  programs use 38h a page at a time; erases are 4 KB (20h). Each program or
  erase waits on the controller's poll of WIP and then reads the security
  register's P_FAIL/E_FAIL. It has deep power-down, woken by the next access.
  Every wait has a timeout and yields through `Config::yield`. A chip still
  busy when a write enable arrives is let finish first. Commands and values
  come from ST's BSP (`stm32l475e_iot01_qspi.c`, `mx25r6435f.h`); Macronix's
  datasheet wasn't read. ([#82](https://github.com/cgriffis46/Claude-iTransport/pull/82))
- `iNorFlash` (`iNetTransport/storage`): what LittleFS needs of a NOR flash.
  `SpiNorFlash` and `QspiNorFlash` both implement it. ([#82](https://github.com/cgriffis46/Claude-iTransport/pull/82))
- `Stm32QspiBus` (`iNetTransport/hw/stm32`): `iQspiBus` on ST's HAL QSPI
  driver with its `_IT` calls, and `Stm32QspiItCallbacks.cpp`, the HAL's weak
  callbacks (compile it into the application). A failed or timed-out
  operation is aborted, and the handle is initialised again if the HAL left
  it in its error state. The clock is changed by `HAL_QSPI_Init` with the
  other prescaler. ([#82](https://github.com/cgriffis46/Claude-iTransport/pull/82))
- `QspiNorFlash_test` (59 checks, with `LITTLEFS_DIR`) on `test/sim/SimQspiNor.h`,
  a simulated MX25R6435F. The simulator models:
  - status, configuration and security registers; QE and the
    high-performance bit (reads above 33 MHz without it come back wrong);
  - WEL, block protection, program and erase times, deep power-down, reset;
  - faults: absent, stuck busy, P_FAIL/E_FAIL, and a power cut mid-program.
  The test checks start-up from many chip states, and LittleFS on it with a
  power cut at each of 23 points (the file is always old or new, never
  corrupt). ([#82](https://github.com/cgriffis46/Claude-iTransport/pull/82))
- `QspiNorFlash_hal_test` (with `STM32L4_HAL_DIR`; x86-64 Linux, no
  sanitizers): `Stm32QspiBus`, `QspiNorFlash` and LittleFS run on ST's real
  `stm32l4xx_hal_qspi.c` over a simulated QUADSPI peripheral
  (`storage/test/stm32/SimQuadSpi`). Its registers are trapped (SIGSEGV and
  single-step), so every HAL access is seen. The simulation covers the FIFO,
  flags, automatic polling, abort, the transfer error past FSIZE, and the
  L475's extra bytes after a read, which ST's HAL clears with an abort. Its
  register rules are general knowledge of RM0351, not checked against it.
  `stm32l475xx.h`'s QUADSPI definitions are copied verbatim (Apache-2.0).
  Across the two tests, 20 deliberate breaks were caught. ([#82](https://github.com/cgriffis46/Claude-iTransport/pull/82))
- The B-L475E-IOT01A bring-up (`examples/b_l475e_iot01a_bringup`) starts with
  the QSPI flash (`Core/Src/flash.cpp`):
  - QUADSPI set up as ST's BSP does (PE10..PE15, AF10, 26.7 MHz, then
    40 MHz);
  - the chip's ID and mode logged;
  - with `-DLITTLEFS_DIR`, LittleFS mounted on the whole chip (formatted the
    first time) and a start counter in `boot.cnt`;
  - flash statistics on the statistics line.
  `assert()` (LittleFS's) now panics with its place, instead of newlib's
  abort. Built with xPack GCC 14 against ST's L4 HAL and FreeRTOS 10.3.1,
  with no new warnings:
  - with LittleFS: 65 KB flash, 60.3 KB RAM;
  - without it: 44 KB flash, 59.1 KB RAM.
  Not run on the board. ([#82](https://github.com/cgriffis46/Claude-iTransport/pull/82))
- `MbedTlsClient` (`iNetTransport/tls`): a TLS 1.2 client connection on mbedTLS
  3.6, an `iTlsSession`, as AWS IoT Core asks for it on port 8883: the server
  checked against the given authorities and name (SNI sent), an optional
  client certificate (RSA or EC P-256 key), optional ALPN. `begin()` refuses
  no authority, no name, or a certificate without its key. `error()`,
  `verifyFlags()` and `alpn()` say how the last handshake went. A
  connection's buffers come from mbedTLS's calloc only while it is open.
  `MbedTlsClient_test` (14 checks) runs it against OpenSSL's `s_server` with
  AWS-shaped certificates (an RSA root, an intermediate, an RSA server
  certificate; EC and RSA client keys; ALPN `x-amzn-mqtt-ca`) and the
  refusals: an untrusted server, another name, the wrong root, no client
  certificate or one from an unknown authority. It also counts mbedTLS's heap:
  a connection peaks at about 31 KB on a 64-bit PC, and once the key's first
  two uses have made its own values (RSA blinding, 1.8 KB), a connection gives
  back all it took. The test certificates are made by
  `tls/test/make_tls_client_certs.sh` (`TlsClientCerts.h`, test only). ([#81](https://github.com/cgriffis46/Claude-iTransport/pull/81))
- TLS in `xMqttClient`: `Config::tls` (an `iTlsSession`, not owned),
  `tlsHandshakeMs`, `tlsRecordMs`, `Stats::tlsFailures`. Each connection starts
  with a handshake (made before the session is shared, so publishers aren't
  held up by it); a failed one is retried with the backoff. A TLS session
  can't be read and written at once, so the MQTT thread waits for bytes with
  the new `xClient::waitReadable()` and reads them under the session's mutex.
  `xMqttTls_test` (56 checks): xMqttClient over MbedTlsClient through the
  simulated W5500 to an `MbedTlsServer` asking for client certificates in
  front of `SimMqttBroker`: connect, subscribe, QoS 0/1 both ways, a 900 byte
  message, 200 publishes from another thread while 60 messages come in (also
  clean under ThreadSanitizer), reconnects with a new handshake, and nothing
  reaching the broker after any refusal. ([#81](https://github.com/cgriffis46/Claude-iTransport/pull/81))
- `MbedTlsServer::Config::clientCaPem`: mutual TLS, every client must present
  a certificate from these authorities. ([#81](https://github.com/cgriffis46/Claude-iTransport/pull/81))
- `iTlsSession::pending()`: decrypted bytes waiting for `read()`. ([#81](https://github.com/cgriffis46/Claude-iTransport/pull/81))
- The B-L475E-IOT01A AWS build (`iNetTransport/examples/b_l475e_iot01a_bringup`,
  `b_l475e_iot01a_aws`, with `-DMBEDTLS_DIR`): the Wi-Fi bring-up's steps, then
  AWS IoT Core on MQTT over mutual TLS (`Core/Src/aws.cpp`): the status
  published to `dt/<thing>/status` every 30 s (QoS 1), `cmd/<thing>/#` logged,
  why a handshake failed in words. The thing in a git-ignored
  `Core/Inc/aws_secrets.h`; Amazon Root CA 1 and 3 in `aws_root_ca.h` (from
  Ubuntu's ca-certificates; amazontrust.com wasn't reachable). Entropy from the
  L475's RNG (`board_rng_init()`, 40 MHz from the PLL's Q output). mbedTLS's
  heap is FreeRTOS's, and an allocation that can't fit is refused before the
  malloc-failed hook can stop the board. The README walks through the AWS
  console (thing, certificate, policy, endpoint). Built with xPack GCC 14
  against ST's L4 HAL, FreeRTOS 10.3.1 and mbedTLS 3.6.2: 138 KB flash, 90.9
  KB RAM (76 KB heap), no warnings. Not run on the board or against AWS.
  X-CUBE-AWS v3.0.0 wasn't used: it is for the B-U585I-IOT02A only. ([#81](https://github.com/cgriffis46/Claude-iTransport/pull/81))

#### Changed
- iAuth's `PasswordCheck` now hashes with no table ([#88](https://github.com/cgriffis46/Claude-iTransport/pull/88)): `hash(iterations)` runs
  the PBKDF2 without a lock, `finish(table)` (under the table's lock) compares.
  `step()` still does both. A check is refused only if that user's entry
  (salt, iterations, hash) changed or the user went: changes to other users
  no longer refuse it, and a role changed meanwhile is the one given.
  `changed()` tells a right password for a changed entry from a wrong one.
  `xShell` hashes outside its table lock. `auth_test` 172 checks.
- The simulated ISS (`iRadio/examples/stm32/l475_davis_iss`) no longer makes
  up wind, rain, UV and solar unless asked: they go out as "no sensor" by
  default, beside the board's HTS221. A CMake level, `ISS_DEBUG` (0..3),
  makes them up for testing a console: 1 wind turning, a rain tip every 3
  minutes, UV and solar; 2 that with fixed temperature, humidity and wind; 3
  that with the 5 minute sweep. `ISS_FIXED_WEATHER` and `ISS_SWEEP` are gone
  (CMake stops if either is ON). Built with xPack GCC 14 at each level with
  no warnings (36.6 to 37.0 KB of flash); not run on the board. ([#86](https://github.com/cgriffis46/Claude-iTransport/pull/86))
- `LittleFsNor` takes any `iNorFlash` (was `SpiNorFlash`), so it runs on the
  QSPI flash too. It no longer includes `SpiNorFlash.h`, so code that uses
  `SpiNorFlash` includes it itself (iWeather's `rain_log_test` does now). ([#82](https://github.com/cgriffis46/Claude-iTransport/pull/82))
- `tls/config/inet_mbedtls_config.h`: the client side (`MBEDTLS_SSL_CLI_C`),
  ECDHE with RSA certificates (`MBEDTLS_RSA_C`, PKCS#1 v1.5 and v2.1, the
  ECDHE-RSA AES-GCM and ChaCha20 suites) and ALPN, for AWS IoT Core's RSA
  endpoints. Still TLS 1.2 only; no certificate dates checked without a clock. ([#81](https://github.com/cgriffis46/Claude-iTransport/pull/81))
- `xMqttClient` makes the TCP connection without holding the session's mutex
  (nobody else uses the connection until it is up). ([#81](https://github.com/cgriffis46/Claude-iTransport/pull/81))
- The B-L475E-IOT01A bring-up: the PLL's Q output divides by 4 (40 MHz, for
  the RNG; unused before), and heap_4.c is compiled per firmware, since the
  AWS build's heap is bigger. ([#81](https://github.com/cgriffis46/Claude-iTransport/pull/81))

#### Fixed
- `EspIdfOneWireBus::begin()` (`hw/esp32`) made its job queue only after
  starting the worker task. The worker (priority 10) ran before
  `xTaskCreate()` returned, found no queue, and spun for ever, starving its
  core: the ESP32-S3 bring-up with the DS18B20 stopped at `app_main()` in
  QEMU. The queue is made first now, and given back if the task can't start.
  `esp32_onewire_test` checks both; its FreeRTOS stand-in can run a hook
  inside `xTaskCreate()`, as a higher priority task would run, and has
  `vQueueDelete()`.
  ([#85](https://github.com/cgriffis46/Claude-iTransport/pull/85))

### 2026-12-06

#### Fixed
- `spirit1`: TX_FIFO_ERROR without TX_DATA_SENT no longer fails the radio
  at once. On the B-L475E-IOT01A it failed twice in 260 packets (state
  `tx_check`, IRQ_STATUS0 0x20, MC_STATE READY): nIRQ falls on the first
  flag of a packet's end, and the status read landed before TX_DATA_SENT was
  latched. The driver now keeps waiting for TX_DATA_SENT and fails only at
  the air time's timeout (air time + 50 ms), so a real underrun is caught
  about 50 ms later than before. `SimSpirit1::fifoErrorLeadUs` raises the
  flag first (a guess at the board's order) and `spirit1_test` (373 checks)
  covers it: the old driver fails 12 of them. Not run on the board yet. ([#79](https://github.com/cgriffis46/Claude-iTransport/pull/79))

#### Added
- The B-L475E-IOT01A Wi-Fi bring-up (`iNetTransport/examples/b_l475e_iot01a_bringup`,
  CMake, FreeRTOS, `README.md`): the ISM43362 through `xWifi` and
  `eswifi::Ism43362`. It starts the module (firmware, MAC), joins, logs the
  module's DHCP address, resolves a name and serves echo on port 7 to 3
  clients for `net_bringup.py --wifi`, with what to look at when a step
  fails and a statistics line every 10 s. The L432 bring-up's `services.cpp`
  is used as it is. Built with xPack GCC 14 against ST's L4 HAL and FreeRTOS
  10.3.1 (the STM32CubeL4 package's; only services.cpp's own warning that it
  can't clear freed stacks) and 10.6.2 (none): 38 KB flash, 58.8 KB RAM (48
  KB heap). Not run on the board. ([#80](https://github.com/cgriffis46/Claude-iTransport/pull/80))
- `Stm32EsWifiSpiBus` (`iNetTransport/hw/stm32`): `iEsWifiBus` on an STM32
  HAL SPI in 16-bit mode, as ST's es_wifi_io.c drives the module (CS, RSTN,
  WAKEUP, READY on EXTI). It is a `BusTransport`, so itransport's
  `Stm32SpiItCallbacks.cpp` completes its transfers. A write is one
  `HAL_SPI_Transmit_IT`; a read takes a word at a time from the interrupt
  while READY stays high (0x0000 sent), drops what doesn't fit and fails
  after 2048 more words. It waits 15 us after chip-select as ST does (DWT,
  bounded), never waits for a transfer, and aborts a stuck one on reset.
  WAKEUP's level is a choice (`wakeHigh`; ST drives it low, Zephyr high).
  `Stm32EsWifiSpiBus_test` (77 checks, 9 deliberate breaks caught) runs the
  real source with itransport's callbacks over a stand-in HAL and a wire to
  `SimIsm43362`, with `eswifi::Ism43362` on top: start, join, DNS, a 3000
  byte echo, an accept, a module that never drops READY and a lost
  interrupt. Not run on a board. ([#80](https://github.com/cgriffis46/Claude-iTransport/pull/80))
- `eswifi::Ism43362` (`iNetTransport/ism43362`): the Inventek ISM43362
  (eS-WiFi) in SPI mode, the B-L475E-IOT01A's Wi-Fi, as an `iWifiDevice` for
  `xWifi`. It is a non-blocking state machine over `iEsWifiBus`, a new
  interface (READY and its rising edges, reset, one chip-select window per
  transfer) that the platform implements. Commands are those ST's es_wifi.c
  and Zephyr's eswifi driver send:
  - start-up and join: reset, prompt, I?, Z5; C1-C4, C0, C?;
  - link: CS and CR polled, a lost link rejoined every `rejoinMs`;
  - sockets 0..3, clients and servers: P0-P8, P?, MR;
  - data and DNS: R1/R2/R0, S2/S3, D0.
  R1, R2 and S2 are resent whenever the socket or the value changes, since
  whether the module keeps them per socket isn't known. A turn passes to the
  next socket only after an R0 or S3: two sockets with different R1 sizes
  otherwise livelocked, found by the test. DHCP only and no SNTP (neither
  driver shows a command for them). Inventek's command reference wasn't read.
  Not run on a module. Cortex-M4, gnu++14 -Os: 6.3 KB code, 3.4 KB RAM.
  - `SimIsm43362` (`iNetTransport/test/sim`) simulates the module byte by
    byte (READY's edges, 0x15 padding, the commands, an AP, DNS, remote
    servers and clients, faults). `Ism43362_test` (203 checks; 17 deliberate
    breaks caught) runs the driver against it.
  - With `-DISM43362_REF_DIR=<STM32CubeL4>/Projects/B-L475E-IOT01A/Applications/WiFi/Common`,
    `Ism43362Ref_test` (35) runs ST's es_wifi.c against the same simulator.
    It showed that an R0 answer for a closed connection must be at least 8
    bytes after its "\r\n" for ST to see the closure. ([#79](https://github.com/cgriffis46/Claude-iTransport/pull/79))
- `hts221<TTransport>` (`isensor/hts221`), with `xhts221`: ST's HTS221
  humidity and temperature sensor on I2C (0x5F), a `Thermometer` and
  `Hygrometer`. It checks WHO_AM_I (0xBC), reads the calibration, and writes
  CTRL_REG1 as 0 then PD|BDU|ODR (1, 7 or 12.5 Hz). It reads both outputs
  when STATUS has both, start to start. When a look finds nothing, it follows
  the chip's own clock. Nothing new for three periods + 500 ms (a power cut)
  restarts it. ST's interpolation is kept expression for expression, and
  humidity is clamped to 0..100. Taken from ST's hts221-pid and stm32-hts221
  (BSD-3); the datasheet was not read. `hts221_test` (48 checks on a
  simulated chip, over a bare transport and the real I2CTransport) and, with
  `-DHTS221_REF_DIR`, `hts221_ref_test`, which runs ST's driver against the
  same simulated chip: 3000 random chips, readings bit for bit and every
  register the same. 10 deliberate breaks were caught. Run on the
  B-L475E-IOT01A (see below). ([#77](https://github.com/cgriffis46/Claude-iTransport/pull/77))
- `l475_davis_iss` sends the board's own HTS221 (I2C2, PB10/PB11, ST's BSP
  settings) as the ISS temperature and humidity. With no reading, or after a
  failure, it sends "no sensor". The log gives the reading every minute.
  Wind, rain, UV and solar are still made up. Built with no warnings (37 KB
  flash). On the board, the Vue console showed 83 F / 25 % outside for
  83.5 F / 24.8 % sent. The console's indoor sensor read 81 F / 27 %. That is
  the same dew point: the sensor reads the board's warmth. ([#77](https://github.com/cgriffis46/Claude-iTransport/pull/77))

#### Fixed
- `DavisIss`: temperature and humidity packets now set byte 4 bit 3, "digital
  sensor" (the value in tenths). Without it a Vantage Vue console read them
  as an analog sensor's counts: 164/134/116 F for 30/50/70 F sent, 96/89/83 %
  for 20/40/60 %. The bit's meaning is weewx-meteostick's decoding, from
  memory (not read here). `DavisProtocol::decode()` reads temperature from
  the top 12 bits only (the low nibble is flags). Seen on the Vue console:
  30 F and 20 % shown for 30 F and 20 % sent. ([#77](https://github.com/cgriffis46/Claude-iTransport/pull/77))
- `spirit1`: on the B-L475E-IOT01A, each packet ended with TX_FIFO_ERROR
  beside TX_DATA_SENT, and the driver faulted and restarted after every
  packet (the board's log: a fault 11 ms after each TX strobe; the packets
  were heard). TX_DATA_SENT now wins. A FIFO error with it is counted
  (`stats().txFifoErrors`); one without it is still a fault. Each fault
  records its state, op, MC_STATE0 and IRQ_STATUS0, and `l475_davis_iss`
  logs them. `spirit1_test` 352 (the simulator's `fifoErrorAtEnd`). Run on
  the board after the fix: no faults in a minute, 24 packets, 24 FIFO flags. ([#77](https://github.com/cgriffis46/Claude-iTransport/pull/77))
- `l475_davis_iss`: the stats line was cut at 160 characters (line buffer
  now 256). ([#77](https://github.com/cgriffis46/Claude-iTransport/pull/77))

#### Added
- A simulated Davis ISS: `DavisIss` (`iRadio/davis`) builds what a Vantage
  Pro2 ISS sends: the 20-packet VP2 sequence, the "no sensor" values, the
  gust packet, the CRC, the hop order and the on-air frame. The facts come
  from DeKay's notes and VPTools' AnemometerTX; no code was taken.
  `DavisIssSender<TRadio>` sends those packets at the station's interval
  from a free-running clock. It loads each packet ahead and fires it on
  time. One missed by half an interval is skipped, and the station hops on.
  Tested by `davis_iss_test`. ([#77](https://github.com/cgriffis46/Claude-iTransport/pull/77))
- `spirit1<TTransport>` (`iRadio/spirit1`): ST's SPIRIT1 (the SPSGRF
  module) as a packet transmitter over an `iBlockTransport`. It starts up,
  sets the radio and packet format, and runs ST's VCO calibration on each
  frequency change. `load()` does the slow work ahead, and `fire()` is one
  TX strobe. It reads the TX IRQs on GPIO3 or polls them, with timeouts
  and restarts. `Spirit1Regs.h` holds ST's register arithmetic.
  - `spirit1_test` (340 checks) runs it on a simulated chip
    (`test/sim/SimSpirit1.h`).
  - With `SPIRIT1_REF_DIR`, `spirit1_ref_test` runs ST's own `spsgrf.c`
    (STM32CubeL4's B-L475E-IOT01A SubGhz example) on the same simulated
    chip. In 1000 random set-ups, the registers are the same as ST's.
    Every calculation matches ST's on 200000 inputs, except where ST's
    data-rate mantissa wraps (`spirit1` picks the nearer rate). ([#77](https://github.com/cgriffis46/Claude-iTransport/pull/77))
- `davis_iss_e2e_test` (55): `DavisIssSender` and `spirit1` on a simulated
  SPIRIT1, through a simulated air, to `davis_rfm69` on a simulated RFM69.
  Stations 1 and 6 are found and every packet is heard over 10 minutes,
  with the right weather. It recovers after a radio fault and refuses a
  25 kHz deviation. ([#77](https://github.com/cgriffis46/Claude-iTransport/pull/77))
- `iRadio/examples/stm32/l475_davis_iss`: bare-metal firmware for the
  B-L475E-IOT01A that sends as a Davis ISS, timed by the RTC on the LSE,
  with made-up weather and a log on the ST-LINK's COM port. Built with
  GCC 14 against STM32CubeL4 (28 KB). Not run on the board. ([#77](https://github.com/cgriffis46/Claude-iTransport/pull/77))
- `l475_davis_iss`: `-DISS_FIXED_WEATHER=ON` sends fixed values (50.0 F,
  30 % RH, 10 mph from 90 degrees) to read a console's scaling. A Davis
  console has heard the board; it showed 124 F and 80 % RH for values that
  were meant to be 60-76 F and 40-70 %, and 134 F and 92 % for the fixed
  50.0 F and 30 % (wind right at 10 mph): its readings fall as ours rise.
  Not yet explained. `-DISS_SWEEP=ON` steps through 30/50/70/90 F, 20/40/60/80
  % RH and 5/10/15/20 mph, 5 minutes each, to map it. ([#77](https://github.com/cgriffis46/Claude-iTransport/pull/77))

### 2026-11-14

#### Added
- `iaqcore<TTransport>` (`isensor/iaqcore`): the ams iAQ-Core indoor air
  quality module (iAQ-Core C continuous, 1 s; iAQ-Core P pulsed, 11 s), from
  its datasheet (v1-00, 2015-Apr-30). Reads the module's 9 bytes each period:
  CO2 equivalent (ppm), TVOC equivalent (ppb), sensor resistance (Ohm) and
  the status byte (OK a reading; RUNIN warming up; BUSY read again, 5 times
  10 ms apart; ERROR counted by `errorStreak()`). Read only: the datasheet
  says addressing the module with the write bit can leave it uncontactable,
  so the driver's one bus call is `readBytes()` and it never calls
  `checkDevice()`. `xiaqcore` (CMSIS-RTOS2). `iaqcore_test` (60 checks) on a
  simulated module that counts every write-bit address (none); 12 deliberate
  breaks caught. Not run against a module. ([#76](https://github.com/cgriffis46/Claude-iTransport/pull/76))

### 2026-11-07

#### Added
- `vl53l8cx<TTransport, N>` (`isensor/vl53l8cx`): ST's VL53L8CX multizone
  time-of-flight sensor (4x4 or 8x8 zones, 1..4 targets a zone) on SPI
  (`iBlockTransport`), for the Ethernet photoeye's zone grid. ST's ULD 1.3.0
  step for step: firmware download (ST's 86 KB firmware vendored unchanged
  in `third_party/st`, compiled once as C), NVM offset, offset and
  crosstalk for the resolution, ST's configuration, resolution, frequency,
  ranging mode, integration time, sharpener, target order, start, frames
  parsed per zone and target (reflectance and target counts included),
  stop and `reconfigure()`, optional LPn, `onInt()`. `xvl53l8cx`
  (CMSIS-RTOS2, flag 0x00100000). ([#74](https://github.com/cgriffis46/Claude-iTransport/pull/74))
- `vl53l8cx_test` (70 checks) on a simulated chip, and with
  `VL53L8CX_REF_DIR` `vl53l8cx_ref_test`/`vl53l8cx_ref4_test`: ST's own ULD
  and the driver on the same simulated chip, 200 random set-ups each, the
  same registers, commands and data, 600 frames the same value for value.
  19 deliberate breaks caught. Compiled for the STM32F207 on
  `Stm32HalSpiBlockTransport` against ST's F2 headers. ([#74](https://github.com/cgriffis46/Claude-iTransport/pull/74))

### 2026-11-06

#### Added
- Time-of-flight rangefinders in isensor, and a `Rangefinder` interface
  (`isensor/inc/Rangefinder.h`, m, NAN without a valid target):
  - `vl53l1x<TTransport>` (`isensor/vl53l1x`): the VL53L1X and VL53L4CD, one
    driver (`vl53l1x_param_t::chip`, the model ID read at start-up). Soft
    reset and boot, ST's ULD `SensorInit()`, distance mode and timing budget,
    inter-measurement period, ROI, offset, crosstalk and thresholds when
    asked, results polled or on GPIO1 (`onInt()`), `reconfigure()`. 16-bit
    registers through `writeBytes()`/`readBytes()`. `xvl53l1x` (CMSIS-RTOS2,
    thread flag 0x00400000).
  - `vl53l0x<TTransport>` (`isensor/vl53l0x`): the VL53L0X, Pololu's
    vl53l0x-arduino sequence (from ST's API) as table-driven scripts, ST's
    soft reset first, the signal limit, VCSEL periods, timing budget, back
    to back or timed ranging, results polled or on GPIO1, ST's PAL range
    status. `xvl53l0x` (thread flag 0x00200000).
  - Simulated chips and host tests (`vl53l1x_test` 84 checks, `vl53l0x_test`
    69); with `VL53L1X_REF_DIR`/`VL53L4CD_REF_DIR` ST's own ULDs
    (stm32duino), and with `VL53L0X_REF_DIR` Pololu's library, run on the
    same simulated chips: every register the same in 1000 random set-ups
    each, the same readings. 30 deliberate breaks caught. ([#73](https://github.com/cgriffis46/Claude-iTransport/pull/73))
- Memory wiped between clients: `winc1500` zeroes a socket's receive buffer
  when its connection ends (also data still arriving as it closes) and its
  message buffer once the module has each message or it is dropped
  (`buffersClear()` for tests); the bring-up's services zero a slot's buffer
  as its client ends (`services_idle_buffers_clear()`); the bring-up's
  `FreeRTOSConfig.h` sets `configHEAP_CLEAR_MEMORY_ON_FREE` (an ended client
  thread's stack), and `services.cpp` warns when the kernel is older than
  V10.5.0 and ignores it. ([#72](https://github.com/cgriffis46/Claude-iTransport/pull/72))
- The bring-up's test services log each client thread's stack high-water
  mark as it ends (`stack N of 1024 B used`), and the `[stats]` line keeps
  the peak for client and listening threads, to size the stacks and the
  FreeRTOS heap from on the board. `BringupServices_test` checks the figures
  through the CMSIS-RTOS2 stand-in (`osThreadGetId`, `osThreadGetStackSpace`). ([#72](https://github.com/cgriffis46/Claude-iTransport/pull/72))
- CLAUDE.md: what is and isn't cleared between clients (stream buffers and
  new stacks are filled; the driver's and the services' buffers and freed
  heap aren't). ([#72](https://github.com/cgriffis46/Claude-iTransport/pull/72))
- Multi-connection tests for the ATWINC1500:
  - `Winc1500_test`'s `testMulti`: 2, 3 and 5 echo servers streaming 16 KB
    each at once (segments 536-1460, writes 256-1024), a reader that stops
    while the others carry on, and all six sockets busy both ways at once.
  - `BringupServices_test`: the bring-up's `services.cpp` on the PC over
    `xWifi` and the simulated module, with a CMSIS-RTOS2 stand-in
    (`test/stub_cmsis/cmsis_os2.h`).
  - `net_bringup.py --clients N` (and `--parallel-kb`): N echo connections
    streaming both ways at once, for the module. ([#71](https://github.com/cgriffis46/Claude-iTransport/pull/71))

- `SpiNorFlash::powerDown()` (`iNetTransport/storage`): deep power-down
  (B9h) once the chip isn't busy, for a battery logger (the rain gauge's
  W25Q32: 0.1 uA there against 10 uA typical, 28 maximum, in standby, from
  Winbond's W25Q32RV Rev E datasheet). The next read, program or erase wakes
  it (ABh) first, so LittleFS needn't know; `asleep()`. A powerDown() whose
  transfer fails still counts as asleep, so the next access wakes it.
  `SimSpiNor` models the wake (tRES1) and power-up (tVSL) delays on a clock,
  counts commands sent to a sleeping chip as misuse, and `FakeNorBus` can
  fail a chosen transfer (`failAfter`). ([#75](https://github.com/cgriffis46/Claude-iTransport/pull/75))

#### Fixed
- `SpiNorFlash::begin()`: the wait after the wake command was 20 calls of
  `Config::yield`, which without a yield is a spin of a few microseconds,
  about the 3 us (tRES1) the chip needs; an ID read sent early finds no
  chip. It now waits until `Config::now` has moved twice (at least 1 ms;
  20 yields without a clock), and reads the JEDEC ID once more, after
  another wake, if the first read finds none (a chip still in its 20 us
  power-up, tVSL). W25Q32JV (Rev I) and W25Q32RV (Rev E) datasheets: both
  EF 40 16, so the RV, the JV's replacement, works unchanged. ([#75](https://github.com/cgriffis46/Claude-iTransport/pull/75))
- `winc1500`: a SEND carried the bytes the previous message left between its
  control part and its data (offset 24 to 87 of the buffer): after a join,
  part of the Wi-Fi passphrase and SSID went to the module in every SEND
  (which ignores them). Each message now starts from a zeroed buffer.
  `SimWinc1500` counts such SENDs (`sendGapDirty`); `Winc1500_test` checks 0. ([#72](https://github.com/cgriffis46/Claude-iTransport/pull/72))
- `winc1500`: two or more connections could deadlock for good. One receive
  buffer was shared by every socket: socket A's leftover data held it, B's
  reply waited in the module, the reply to A's SEND waited behind B's, so
  A's writes and then its reads stopped. Each socket now has its own
  buffer, and `heldReplies` stays 0. The new tests fail on the old driver. ([#71](https://github.com/cgriffis46/Claude-iTransport/pull/71))

#### Changed
- `winc1500<TTransport>` is now `winc1500<TTransport, SOCKETS>`: the socket
  count (1-7) is a template argument, replacing `winc_param_t::sockets`, and
  sizes the buffers (about 2.5 KB plus 1572 bytes a socket).
- The bring-up's test services: a thread per client, as `xHttpServer` does,
  instead of one connection at a time per service. The ATWINC1500 build
  serves three echo clients at once (48.8 KB RAM, was 45.6). The service
  counters are atomic, as several threads now add to them. ([#71](https://github.com/cgriffis46/Claude-iTransport/pull/71))
- CLAUDE.md: block transfers over 248 bytes are no longer listed as untested
  on the ATWINC1500: the echo to 16 KB on the module (#67, #68) read 1460
  byte segments in one transfer each, and nothing splits a SEND either.
  No code changes. ([#70](https://github.com/cgriffis46/Claude-iTransport/pull/70))

### 2026-11-03

#### Added
- itransport: `ModbusRtuMaster` (`inc/ModbusRtu.h`, `inc/ModbusRtuMaster.h`,
  `src/ModbusRtuMaster.cpp`), a non-blocking Modbus RTU master (0x03, 0x04,
  0x06) on any `iTransport`, shared by the devices on an RS485 bus; the line
  must be quiet for the gap before each request, optional local echo
  check, `setWake()` and `sleepHintMs()` for an RTOS thread.
  `modbus_rtu_master_test`. ([#69](https://github.com/cgriffis46/Claude-iTransport/pull/69))
- `iWeather/wind` (`weather_wind`): Claude-WX's wind vane. `Rs485WindVane`
  (the AS5600 vane board over Modbus, `WindVaneRegisters.h`), `AdcWindVane`
  (on an `iAnalogInput`), `WindVaneBase` (north offset, reversed),
  `WindVectorAverager<N>` and the `VectorMeanWindVane<N>` decorator (2 and
  10 minute speed-weighted vector means, sigma-theta). Ported from a
  claude.ai session's `isensor_wind` (pushed to Claude-WX) onto `iTransport`
  and `iAnalogInput`; the line's gap is now also counted from the last byte
  heard, and the vane's poll runs start to start. `wind_test` (62 checks).
  Compiled for Cortex-M4F and M0+ as gnu++14; not run on hardware.
  ([#69](https://github.com/cgriffis46/Claude-iTransport/pull/69))

### 2026-10-31

#### Changed
- CLAUDE.md: the ATWINC1500 rejoined by itself after its network went away
  twice on the owner's board (the access point's firmware update, then its
  "disable" button), and `net_bringup.py --wifi` passed afterwards;
  rejoining is no longer an open item. No code changes.
  ([#68](https://github.com/cgriffis46/Claude-iTransport/pull/68))
- `net_bringup.py` and `BRINGUP.md`: `--wifi` is for the ATWINC1500 build too
  (echo only). ([#67](https://github.com/cgriffis46/Claude-iTransport/pull/67))
- CLAUDE.md: the ATWINC1500 driver's first run on a module (the NUCLEO-L432KC
  bring-up with Adafruit's breakout, firmware 19.6.1: start-up, join, DHCP,
  DNS, time, the echo service listening), how the breakout was updated from
  19.4.4, the faults found on the way, and what captures of Microchip's own
  driver against 19.6.1 confirmed in `WincProtocol.h` (boot, HIF registers,
  connect, DHCP, DNS, time, accept, recv, send) and where it differs. The
  logic analyser's limits (4 channels, 10 MS/s: SPI at 2.5 MHz to decode)
  and the Nucleo's SB16/SB18 under "Debugging on hardware". No code changes.
  ([#66](https://github.com/cgriffis46/Claude-iTransport/pull/66))

#### Fixed
- `winc1500`: an 8 KB echo stalled on the owner's board. The module answered
  a RECV with a 1460 byte TCP segment, the driver read 1400 of it and left the
  rest, and with it the module's next message, waiting for the reader; the
  echo service was waiting on a write whose SEND reply was that next message.
  `winc_rx_bytes` is now 1572, the most a RECV reply can carry within the HIF
  limit, so every reply is read whole and released at once (172 bytes more
  RAM). `Winc1500_test`'s `testFlood`: 1460 and 1572 byte replies to a reader
  with 100 bytes of room, while it writes twice: both writes go out (the
  second didn't with 1400). ([#67](https://github.com/cgriffis46/Claude-iTransport/pull/67))
- `winc1500`: the PC test script's churn test failed at its first connection.
  A connection the module accepted while the echo service was between a close
  and its next listen() was closed at once; it is now kept (one per port) for
  the next listen() and closed after 2 s if nobody comes. `Winc1500_test`
  checks the hand-over with data sent while waiting, a second peer turned
  away, and the 2 s limit (without the backlog six checks fail). ([#67](https://github.com/cgriffis46/Claude-iTransport/pull/67))
- iNetTransport 38/38 at ITRANSPORT_DEBUG 0 and 3; the L432KC bring-up builds
  without warnings (192 bytes more code, 200 more RAM). On the module
  (`net_bringup.py --wifi`): connect, echo from 1 byte to 16 KB, latency and
  50 connect/echo/close cycles all pass. ([#67](https://github.com/cgriffis46/Claude-iTransport/pull/67))

### 2026-10-28

#### Fixed
- `Stm32HalSpiBlockTransport`: reads put 0x00 on MOSI. ST's
  `HAL_SPI_Receive_IT`/`_DMA` on a full-duplex master transmit the
  receive buffer itself (`HAL_SPI_TransmitReceive_*(pData, pData)`, read
  in the L4 HAL V1.18.2), so each read sent whatever the buffer held: on
  the owner's ATWINC1500 the byte just received (its echo `CA`/`C9`) went
  straight back, which the module takes as a new command, so start-up
  failed after the chip ID read. The buffer is zeroed first;
  `SpiBlockTransport`'s rule is now that a read clocks out 0x00 (the Pico
  transport already did). New `stm32_spi_block_transport_test`: the real
  transport and callbacks on a stand-in HAL whose receive sends the buffer
  as ST's does; reads by interrupt and DMA fail without the fix. iTransport
  15/15 at ITRANSPORT_DEBUG 0 and 3, iNetTransport 38/38. ([#65](https://github.com/cgriffis46/Claude-iTransport/pull/65))


#### Changed
- `winc1500`: `winc_stats_t` also records what came back on MISO while the
  driver waited for a command's echo and wasn't it (`echoMisses`, and the
  bits ever 1, always 1 and last: `echoOr`, `echoAnd`, `echoLast`), so a
  silent module (always 0xFF), a MISO held low or joined to MOSI (always
  0x00) and miswiring or noise (varying) can be told apart without a logic
  analyzer. The L432KC bring-up prints it after `[winc] no answer on
  SPI1` and on each `[stats]` line until the module starts. Asked for after
  the owner's first runs with the Adafruit breakout, whose captures showed
  MISO copying MOSI. `Winc1500_test`: the bytes always 0xFF, always 0x00,
  none before any access (a deliberate break of the recording caught);
  iNetTransport 37/37; the firmware built for the L432KC in all three
  configurations without warnings. ([#65](https://github.com/cgriffis46/Claude-iTransport/pull/65))
- The L432KC network bring-up moved into the STM32CubeIDE CMake project
  `iNetTransport/examples/stm32l432kc_atwin1500c_bringup` (the owner's
  template): its sources (`Core/`), the guide (`BRINGUP.md`) and the build
  rules (`bringup.cmake`, shared with `stm32l432kc_bringup`, which still
  builds the same firmware from the command line). The CubeIDE project
  builds the ATWINC1500 firmware by default, the command-line one the W5500.
  The STM32CubeL4 package is found in `~/STM32Cube/Repository` (the newest
  version, or `STM32CUBE_L4_DIR`). The startup file comes from the package:
  CubeIDE's empty-project startup names the DMA1 channel and TIM6 vectors
  differently, so the SPI DMA and HAL tick handlers would never have run.
  The network to join can be put in a git-ignored `Core/Inc/wifi_secrets.h`
  (from `wifi_secrets.h.example`); without one the firmware stops before the
  join and says so. `sysmem.c` (CubeIDE's `_sbrk`, which keeps the heap off
  the main stack) is built in both. The two build folders committed with the
  template (`Debug/`, `build/`) are removed and ignored. Built here as
  CubeIDE runs it (Unix Makefiles, its toolchain file, Debug and Release)
  and from the command line in all three configurations, from a path with a
  space, against ST's cmsis_device_l4 and the V1.18.2 HAL and FreeRTOS:
  no warnings; the ATWINC1500 image 55.6 KB flash, 47.6 KB RAM. Not opened
  in CubeIDE, not run on the board.
  ([#63](https://github.com/cgriffis46/Claude-iTransport/pull/63))
- `WebAuth`: `Config::users` is now copied at construction, and a table
  breaking a rule (a name empty, over `kMaxName` or given twice, a role of
  None) gives no users rather than some of them. ([#62](https://github.com/cgriffis46/Claude-iTransport/pull/62))
- `iWeather/rain`: Weather Underground's upload fields checked against
  openHAB's `wundergroundupdatereceiver` (which cites WU's PWS Upload
  Protocol page) and pywws: `rainin` is rain over the past hour,
  `dailyrainin` since the start of the day, as `RainAccumulator` already
  computes them. Noted in `RainAccumulator.h`, the README and CLAUDE.md,
  with the upload URL and parameters the gateway will need. WU's page
  itself couldn't be reached from here. No code changes.
  ([#61](https://github.com/cgriffis46/Claude-iTransport/pull/61))

#### Added
- A secure captive portal's parts for a Wi-Fi device (first user: the
  hydroponics bucket's ESP32-S3) ([#62](https://github.com/cgriffis46/Claude-iTransport/pull/62)):
  - `CaptiveDns` (`iNetTransport/dns`): the portal's DNS server as an
    `iUdpResponder`. Every A (or ANY) query of class IN is answered with
    the portal's address. Other types get "no data", other opcodes
    NOTIMP, and anything but one question FORMERR. Responses, short
    datagrams and unreadable names (compression pointers, labels over 63,
    names over 255) get nothing. EDNS records are dropped, and the
    reply is at most 16 bytes longer than the query. `CaptiveDns_test`
    (47 checks; 8 deliberate breaks caught) uses hand-made queries, this
    repository's `DnsClient`, and glibc's resolver (`res_nquery`,
    `ns_parserr`) over a socket.
  - `SocketUdpServer` (`iNetTransport/sockets`): any `iUdpResponder` on a
    bound UDP socket of lwIP or the OS. `pump(timeoutMs)` waits with
    select(), never spinning. `SocketUdpServer_test`, and `Lwip_test`
    runs `CaptiveDns` through it on lwIP 2.2.1, resolving names through
    `SocketNetDevice`'s DNS client. `NetSockets.h` gained `selectWait()`.
  - `CaptiveRedirect` (`http/HttpRedirect.h`): port 80 of the portal.
    While active, a Host that isn't the device's own gets a 302 to the
    portal page, uncached. These are the probes of Android, Apple,
    Windows, Firefox and GNOME, or any page. The device's own host (an
    IPv4 address, `.local`, the names given) goes to HTTPS as with
    `HttpsRedirect`. `CaptiveRedirect_test` (6 breaks caught).
  - `WifiProvisioner` (`iNetTransport/provision`, pure logic): when the
    setup AP runs.
    - With no credentials it runs, untimed.
    - Otherwise it opens only through a gesture: BOOT pressed within
      10 s of power-up and held 5 s, for a 10 min window. The window is
      extended while a client is on it, up to 30 min. Holding BOOT at
      reset can't be the gesture: it is GPIO0, a strapping pin.
    - Held to 15 s, BOOT asks for a factory reset.
    - Credentials saved on the AP keep it up until 10 min after the
      station has its address.
    - It never reopens because the station is failing.
    - `provision::makePassword()` makes the AP's password: 12 characters
      from 56 with no look-alikes, uniform, about 70 bits.
    - `WifiProvisioner_test` (9 breaks caught).
  - `EspIdfWifi` and `EspIdfSettings` (`iNetTransport/hw/esp32`):
    - `EspIdfWifi` applies the provisioner's modes to ESP-IDF's Wi-Fi
      (v5.3.2): the AP on WPA2-PSK; the station on WPA2 or better (open
      only without a password), retried every 5 s from an esp_timer.
      The AP's password can be given after `begin()` (`setApPassword()`):
      a device that makes its own wants the radio running first, since
      ESP-IDF's RNG is truly random only then.
    - Its events go to a callback, and it is `SocketNetDevice`'s
      platform. While the AP is up, the address reported stays the AP's,
      because an address change drops every socket.
    - `EspIdfSettings` is NVS: blobs and strings, each committed.
    - `esp32_wifi_test` (8 breaks caught) runs both behind stand-in
      ESP-IDF headers (`test/esp32/sim`) over a simulated radio.
  - `DeviceCert` (`tls/`): a device's own ECDSA P-256 key and
    self-signed certificate, made at first start:
    - X.509 v3, CA:FALSE, digitalSignature, serverAuth.
    - subjectAltName DNS names and IPv4 addresses, in the order given.
    - A 16 byte random serial, valid 2025 to 2049.
    - Its inputs are checked, dates included.
    - `DeviceCert_test` reads it back with `openssl x509`, `pkey` and
      `verify`, and with mbedTLS. `Tls_test` serves HTTPS with one to curl
      (by IP and by name) and to openssl s_client.
    - `inet_mbedtls_config.h` gained the four write modules it needs
      (ESP-IDF's default configuration has them).
  - `WebAuth::setUsers()`, `userCount()`, `hasUsers()`, `endSessions()` and
    `WebPassword::makeUser()`: users changed at run time (stored on the
    device, a first admin from a setup page).
    - WebAuth keeps its own copy of the table, and `setUsers()` ends every
      session and clears lockouts.
    - A login whose password was being checked while the users changed is
      refused.
    - With no users, logins answer 503 "not set up".
    - `WebAuth_test` (8 breaks caught; TSan clean) and `Tls_test`
      (`makeUser()` entries logging in over HTTPS).
  - Not run on an ESP32, nor compiled with ESP-IDF's toolchain (its install
    wasn't allowed here).
- `iWeather/` (a new module) with `rain/`: firmware logic for Claude-WX's 8"
  tipping-bucket rain gauge (0.01" a tip), for an STM32L432KC node on FreeRTOS
  with an external RTC, SPI NOR + LittleFS and MeshCore over an SX1262.
  - `TipCounter`: 100 ms debounce lockout in the reed switch's interrupt; a
    tip total that never goes back, bounces, and the last and shortest
    interval.
  - `rateNow()`: rain rate from the tip interval, decaying to 0 after 15
    minutes (Davis-style; general knowledge).
  - `TimeBase`: UTC from the tick, guarded by a sequence count, so tips that
    fall before the time is known are dated once it is.
  - The monthly log (`RainLog`): `rain/YYYY-MM.bin`, a 16-byte header plus a
    4-byte record a tip (ms since the month's start). `RainLogWriter` splits
    batches by month, clamps a clock set back, and never writes into a file
    that isn't its own. `RainLogReader` finds a time by binary search. The
    tip total is saved in `rain/total`. `iRainStore` is the file system as
    the log sees it; `LittleFsRainStore` runs it on iNetTransport's
    `LittleFsNor`.
  - `LogBatcher`: writes at 32 tips or 60 s. `xRainLogger`: the interrupt
    and logger task on a native FreeRTOS stream buffer (trigger level 32
    stamps), every wait with a timeout.
  - The MeshCore messages: the report (0xFF52, 20 bytes: total, time, rate,
    peak, battery, bounces, flags) and the time sync (0xFF54, 10 bytes), with
    `timeSyncSteps()` (step only past 2 s). `ReportScheduler`: at once at
    the first tip of a storm, every 60 s while raining, every 15 min dry.
  - `RainAccumulator` (the gateway): the last hour and today since local
    midnight (WU's `rainin`/`dailyrainin`) from tip totals; lost reports
    lose nothing, and long silences and resets make a figure invalid rather
    than wrong.
  - Tests: `rain_core_test` (102 checks), `rain_log_test` (103),
    `rain_log_lfs_test` (178, with `LITTLEFS_DIR`: on a simulated W25Q16,
    with a power cut at every flash operation of an append),
    `rain_accumulator_test` (46), `xrain_logger_test` (39, on a FreeRTOS
    stand-in whose stream buffer follows V10.5.1's `stream_buffer.c`). 17
    deliberate breaks caught. Compiled for Cortex-M4F with `-std=gnu++14
    -fno-exceptions -fno-rtti` against FreeRTOS V10.5.1's headers with no
    warnings.
  - Not run on a board; no node or gateway application yet. ([#60](https://github.com/cgriffis46/Claude-iTransport/pull/60))

#### Fixed
- The L432KC bring-up's package search (`bringup.cmake`) took the zip CubeMX
  downloads (`stm32cube_fw_l4_v1182.zip`) for the package on Windows, where
  the glob ignores case and the version sort put it first, and stopped with
  "STM32L4 HAL not found". Only a folder with the HAL in it is taken now,
  and the error lists what was looked at. Checked with a zip and an empty
  folder beside the package (the owner's report, from CubeIDE on Windows).
  ([#64](https://github.com/cgriffis46/Claude-iTransport/pull/64))
- `wifi_secrets.h.example` holds the placeholders again. The firmware reads
  only `wifi_secrets.h` (git-ignored), never the example, so a network
  written into the example is both public and unused.
  ([#64](https://github.com/cgriffis46/Claude-iTransport/pull/64))

### 2026-10-26

#### Added
- `EspIdfOneWireBus` / `EspIdfOneWireTransport` (`iTransport/itransport/hw/esp32`):
  1-Wire on an ESP32 UART, so `ds18b20` (and `xds18b20`) run on an ESP32.
  `OneWireUartTransport`'s slots (Maxim AN214) are sent and heard back by a
  worker task, as `EspIdfI2CBus` runs I2C: ESP-IDF's UART driver has no
  "sent" or "n received" callbacks. The thread that issued an operation
  waits on `FreeRtosTransport`'s flag; a short echo is reported as an error
  and the input is flushed. Two pins (ESP-IDF v5.3.2's `uart_set_pin()`
  makes RX an input): TX made open drain *before* `uart_set_pin()`, since
  `gpio_set_direction()` routes the pin back to plain GPIO output (read from
  ESP-IDF's gpio.c and uart.c). Constructor shape as
  `Stm32HalOneWireTransport`: (bus, mutex).
  - `esp32_onewire_test` (55 checks; three deliberate breaks caught: set-up
    order, the flushes, a short echo accepted) on a simulated line with a
    DS18B20 (`test/esp32/SimOneWireLine.h`), and `ds18b20_esp32_test` (13)
    running the real driver end to end over it.
  - The stand-ins gained `driver/gpio.h`, `uart_set_baudrate()`,
    `uart_flush_input()` and a line hook on a UART port.
  - Not run on a chip; not compiled with ESP-IDF's toolchain here. ([#59](https://github.com/cgriffis46/Claude-iTransport/pull/59))

- `iAnalogInput` (`iTransport/itransport/inc`): an analog input as a driver
  sees it, the latest averaged millivolts with their time and sample count;
  `read()` never waits.
- `EspIdfAdcScanner` (`hw/esp32`): ADC1 channels sampled by the ADC's DMA
  (ESP-IDF's continuous mode, checked against v5.3.2), averaged per window
  and calibrated per channel (curve fitting), each an `iAnalogInput`. Not
  `adc_oneshot_read()`, which in v5.3.2 waits for the conversion in a loop
  inside a critical section. The pattern keeps the S3's 4 bit channel
  (ESP-IDF's example masks it to 3 bits, which would turn channels 8 and 9
  into 0 and 1). Published with a seqlock. `esp32_adc_test` (34 checks; two
  breaks caught) behind new stand-ins `sim/esp_adc/`.
- `isensor/analog`: `analog::PhProbe` (two-point calibration in buffers,
  Nernst slope by absolute temperature, pivoting on pH 7) and
  `analog::EcProbe` (zero point and one standard, EC brought to 25 C with
  alpha 0.02, TDS on the 500 or 700 scale), both over an `iAnalogInput`,
  board-independent, NAN when uncalibrated, stale, invalid or out of range.
  The electrochemistry is general knowledge, not a probe maker's datasheet.
  `analog_probe_test` (38 checks). ([#59](https://github.com/cgriffis46/Claude-iTransport/pull/59))

- `xgzp6857d<TTransport>` (`isensor/xgzp6857d`): CFSensor's XGZP6857D (and
  the XGZP68xxD family) gauge pressure sensor on I2C (0x6D). Reads 0xA5 once
  as a check, then each period (start to start) writes 0x0A to 0x30 (Sco and
  a combined conversion), polls until Sco clears (40 ms at most) and reads
  0x06..0x0A: Pa = signed 24 bit count / K (K from the part's range: 512 for
  0-10 kPa), C = signed 16 bit count / 256. `xxgzp6857d` sleeps with
  osDelay. From ESPHome's and Zephyr's drivers, which agree; CFSensor's
  datasheet couldn't be downloaded here. The oversampling register is left
  at the factory setting. `xgzp6857d_test` (37 checks over a bare transport
  and the real I2CTransport; four breaks caught). Not run on a chip. ([#59](https://github.com/cgriffis46/Claude-iTransport/pull/59))

- `writeTagsJson()` (`iDisplay/hmi`, `xTagJson.h`): the answer to
  `GET /api/tags?names=...` that the HMI preview page's Live mode reads,
  from any `iTagSource` (an `xTagTable` of the application's variables, so a
  device without PLCTransport can serve the page itself). Numbers to 6
  significant digits without printf (through `formatNumber`), booleans,
  `null` for NaN/infinity or a failed read (the page shows `--`), `"error"`
  for an unknown name (listed as not on the device), names percent-decoded
  and JSON-escaped, 64 names and 64 bytes a name at most, 0 rather than a
  cut-off answer when the buffer is too small. No iNetTransport dependency.
  `tag_json_test` (26 checks) and `tag_json_page_test` (node: the answer
  parsed by the page's own `hmi_render.js`). ([#59](https://github.com/cgriffis46/Claude-iTransport/pull/59))

#### Changed
- The HMI preview page (`hmi_gen.py`'s `preview_template.html`) opens in
  Live mode when its address ends in `#live`, so a device serving it (and
  redirecting `/` to it) shows its own values at once, never the JSON's
  made-up samples. Without `#live` it opens on the samples, as before.
  `hmi_preview_ui_test.cjs` checks it in Chromium (a break caught). ([#59](https://github.com/cgriffis46/Claude-iTransport/pull/59))

#### Fixed
- `ds18b20`: a failure (no presence, a bus fault, a bad CRC) now sets the
  reading to NAN (`onFail()`), as every driver's should; before, an
  unplugged or shorted probe kept reporting its last temperature. ([#59](https://github.com/cgriffis46/Claude-iTransport/pull/59))
- `CHANGELOG.md` and `CLAUDE.md`: main's merge 7536477 (bringing in
  `davis_sx1276`, which was written on an older checkout) had dropped
  about 465 changelog lines and 426 CLAUDE.md lines added since: the
  2026-10-17 to 2026-10-24 entries (`bme680`, `bmp390`, `ds3231`, iCan,
  `xTerminal`, `xTagTable`, masked text fields, ...) and the matching
  notes. Restored from b1ba77f with the `davis_sx1276` text added on top,
  when merging main into pull request
  [#58](https://github.com/cgriffis46/Claude-iTransport/pull/58). No code
  was lost.

### 2026-10-25

#### Added
- ESP32 support for the I2C drivers and the GUI (`iTransport/itransport/hw/esp32`),
  for the ESP32-S3 bring-up in ESP32-xSensor-Library:
  - `EspIdfI2CTransport` and `EspIdfI2CBus`: I2C through ESP-IDF's `i2c_master`
    (checked against v5.3.2). A transport's call only queues the transfer;
    the bus's worker task runs ESP-IDF's blocking call and ends it with
    `BusTransport::onTransferComplete()`, which wakes the driver's thread
    through `FreeRtosTransport` as the STM32's I2C interrupt does. One
    ESP-IDF device handle per address, made on first use (16 at most).
    Blocking `probe`/`readRegs`/`write`/`read`/`reset` for a bus scan.
    `esp32_i2c_test` (95 checks) behind stand-in ESP-IDF headers.
  - `EspIdfCmsisOs2.cpp`: CMSIS-RTOS2 on ESP-IDF's FreeRTOS (ARM's own
    `cmsis_os2.h` V2.1.3, Apache-2.0, copied unchanged): kernel ticks,
    threads, thread flags, delays, mutexes, message queues and timers, so the
    `x*` drivers, `FreeRtosTransport` and `xGui` run unchanged. Thread flags
    are read before waiting and cleared only when a wait succeeds. That
    matters because a FreeRTOS notify-wait blocks while no notification is
    pending, even with the bits wanted already set. Releasing a plain mutex
    the caller doesn't hold returns `osErrorResource`; FreeRTOS would assert.
    `esp32_cmsis_os2_test` (155 checks) runs it on FreeRTOS's own kernel
    (V10.5.1, as in ESP-IDF v5.3.2) on its POSIX port, including
    `EspIdfI2CTransport` with a real worker task and two threads sharing
    the bus. Built when `FREERTOS_KERNEL_DIR` is given. 12 deliberate breaks
    were tried against the two tests and all were caught.
  - `EspIdfDebugPort.h`: DebugLog's port (esp_timer ms, a spinlock, GPIO pins).

#### Changed
- `EspIdfUartTransport::kMaxWrite` is 128 bytes (was 64): DebugLog and
  iDisplay's `xTerminal` hand a UART up to 128 bytes at a time, and a refused
  write is retried, so both would have stalled for ever.
  ([#58](https://github.com/cgriffis46/Claude-iTransport/pull/58))

### 2026-10-24

#### Added
- `davis_sx1276<TTransport>` (iRadio `davis/`): the Davis ISS receiver on an
  RFM95W (SX1276) in FSK mode, with `xdavis_sx1276` for FreeRTOS.
  - The same schedule, settings, packets, stats and clock handling as
    `davis_rfm69`; `davis_sx1276_param_t` adds `dio2_interrupt`.
  - Startup puts the chip to sleep before FSK (LongRangeMode only changes
    in sleep), clears LowFrequencyModeOn, calibrates the image (RX chain)
    in the band, and reads the mode and sync word back. `setBand()`
    calibrates again.
  - RSSI and the AFC correction are read at SyncAddress (DIO2, or
    polled), while the packet is on the air; `stats().rssi_late` counts
    packets where that was missed.
  - `SX1276FskRegs.h`: the FSK registers used, from Semtech's
    LoRaMac-node.
  - Tested in `davis_sx1276_test` and `xdavis_sx1276_test` against a new
    simulated SX1276 in FSK mode (`test/sim/SimDavisSx1276.h`). Not run
    against an RFM95 or an ISS.

- `xTextField::setMask(char)`: a password field. Every character but the
  one being edited is drawn as the mask, so the value never shows whole;
  `value()` and the buffer keep the real text. For a Wi-Fi password.
- `xGuiCore::setIdleHome(refreshes)`: back to the home screen after that
  many Refresh events in a row with no key or other event between them
  (the sketch's unused `DisplayTimeout`). Off by default; nothing happens
  at home. `gui_test` checks both (two deliberate breaks caught).
  ([#57](https://github.com/cgriffis46/Claude-iTransport/pull/57))
- `bme680` implements isensor's `Barometer`, `Thermometer`, `Hygrometer`
  and `Altimeter`, so a `SeaLevelBarometer` can wrap it like the bme280.
  The getters are const, NAN until the first reading and after a failure,
  and leave `newData()` alone. The altitude comes from the pressure and a
  sea-level reference (`setSeaLevelPressure()`, 101325 Pa until set) by
  the standard atmosphere's formula, as `BMP280Sensor` does. Tested in
  `bme680_test`, including a `SeaLevelBarometer` around the driver.
  ([#54](https://github.com/cgriffis46/Claude-iTransport/pull/54))
- `ds3231` (`isensor/ds3231`): a DS3231 real-time clock driver, non-blocking
  on `SensorStateMachine`, and a `Thermometer`.
  - Each period (start to start) it reads all 19 registers, 0x00..0x12, in
    one transfer: the time, both alarms, control, status, aging and
    temperature.
  - Writes are queued and each is one transfer: the time (then OSF
    cleared), the alarms, status, control, the aging offset, and a
    temperature conversion (CONV, skipped while BSY) after an aging change.
  - Control is built from the parameters and the alarms, never read back
    and modified. A read that finds control or the 32kHz enable changed
    (a reset without a battery, another master) writes it again and counts
    it (`reconfigs()`).
  - OSF set: `timeValid()` false until `setTime()`.
  - Status writes clear only the flags meant (0 clears, 1 keeps), so an
    alarm flag set since the last read isn't lost.
  - Alarms 1 and 2 (`setAlarm()`, `disableAlarm()`, `alarmFired()`): every
    second (1 only), every minute, second (1 only), minute, hour, date or
    weekday matches. Flags are polled and cleared; with INTCN the INT/SQW
    pin goes low for an enabled alarm, and `readNow()` may be called from
    its interrupt.
  - The INT/SQW pin as a 1 Hz..8.192 kHz square wave (optionally on
    battery), and the 32kHz output on or off.
  - `ds3231_probe_regs()`: a read-only look at 0x0E..0x12 to tell a DS3231
    from a DS1307 at the same address.
  - The register map, the alarm masks, the status flag rules, CONV/BSY,
    the aging step and the reset values are general knowledge (RTClib and
    Linux's rtc-ds1307.c agree), not yet checked against the datasheet.
  - `ds3231_test` (90 checks): a simulated chip at register level (time,
    alarm matching each second, flag rules, conversions, power loss,
    the pointer wrapping after 0x12) over a bare transport and the real
    `I2CTransport`. Nine deliberate breaks are caught.
  ([#53](https://github.com/cgriffis46/Claude-iTransport/pull/53))

#### Changed
- `xdavis_rfm69` is now `xdavis<davis_rfm69<TTransport>>`: the task layer
  moved, unchanged, into `hw/freertos/inc/xdavis.h` so the SX1276 receiver
  shares it. `xdavis_rfm69<TTransport>` is an alias and is used as before.
- `test/sim/SimDavis.h`: `Iss::tick()` takes any simulated radio, and
  calls `airSync()` as the sync word goes by.
- `ds3231` checked against Maxim's DS3231 datasheet (19-5170, Rev 10): the
  address, the register map and its wrap after 12h, the START latch, the
  alarm mask table, the control and status bits and power-on values,
  A1F/A2F (writing 1 leaves them), OSF, CONV/BSY, the aging offset, the
  temperature format. Corrected: BBSQW keeps only the square wave going on
  battery (with BBSQW 0 the pin is high impedance there). The simulated
  chip now follows the datasheet's CONV/BSY timing and power-on day 1.
  ([#56](https://github.com/cgriffis46/Claude-iTransport/pull/56))
- CLAUDE.md and iDisplay's README: on the L432KC bring-up in PuTTY, a `> `
  prompt on the `xCell`'s last row took typing and Backspace (the owner's
  report). Whether it is `xShell` or the bring-up's own command line wasn't
  checked; `xShell`'s commands are still tried only in the tests.
  ([#55](https://github.com/cgriffis46/Claude-iTransport/pull/55))
- `RtcDate.h` (`isensor/inc`): the date and time (`rtc::rtc_time_t`),
  weekday, validity, Unix conversions, BCD and the hours register, shared
  by the RTC drivers. `ds1307_time_t` is now a typedef of it, and
  `ds1307_weekday()`, `ds1307_valid()`, `ds1307_to_unix()` and
  `ds1307_from_unix()` keep their names; `ds1307_test` passes unchanged.
  ([#53](https://github.com/cgriffis46/Claude-iTransport/pull/53))

#### Fixed
- `ds3231`: a conversion counts as running while BSY or CONV is set, and
  from the driver's own CONV write until a read shows both clear. The
  datasheet says CONV stays 1 until the conversion it started ends, while
  BSY only rises about 2 ms after it, and that CONV can't start a
  conversion during one. A second aging change made during a conversion
  used to write CONV into it (so it wasn't applied until the temperature
  next changed); its conversion now starts once a read shows the first
  ended. `ds3231_test` (92 checks) has the case; the previous driver fails
  it.
  ([#56](https://github.com/cgriffis46/Claude-iTransport/pull/56))
- `bme680`: periods start to start through `SensorStateMachine::nextPeriod()`,
  so a thread that wakes late no longer pushes every later measurement back
  (checked in `bme680_test` with every sleep a tick late: it failed before).
  ([#54](https://github.com/cgriffis46/Claude-iTransport/pull/54))

### 2026-10-19

#### Fixed
- Start-to-start periods no longer drift by however late each start is
  noticed. `SensorStateMachine::nextPeriod()` moves the period's start on by
  exactly one period, falling back to now when that is a period or more
  behind (a held thread, a fault) or ahead (a measurement asked for early).
  The L432KC bring-up's thread adds a tick to every sleep, and its
  MPL3115A2 measured every 5001 ms (a Saleae capture). Used by `AHT20`,
  `bmp280`, `HTU21DF`, `lps35hw`, both `lsm303dlhc` halves, `mpl3115a2` and
  `Si7021` (its periodic start; a requested measurement still restarts the
  period). `mpl3115a2_test` checks the starts stay on a 5000 ms grid when a
  tick is added to every sleep (with the old code: 5134, 10135, 15136...).
  ([#49](https://github.com/cgriffis46/Claude-iTransport/pull/49))

#### Added
- The HMI on a serial terminal (iDisplay `terminal/`, `idisplay_terminal`):
  - `xTerminal<COLS, ROWS, LOG_ROWS, LOG_COLS>`: a VT100 terminal (PuTTY,
    screen, minicom) as a display over any `iTransport`, the panel's size,
    framed, with an optional log pane. Only changed cells are sent. Two
    128 byte buffers take turns. A UART that stays busy for 1 s fails the
    display, which backs off and repaints.
  - `xTerminalKeys`: arrows, Enter, Backspace/Delete/Esc Esc as Back,
    Ctrl-L to repaint.
  - `xDisplayMirror`: one GUI on the panel and the terminal at once.
  - `xLogLines` and `xLogScreen`: the debug log's last lines on the
    terminal's pane or a screen, fed by the new `dbg::setTap()`
    (itransport), which works with or without a UART.
  - `xShell`: a command line (`help`, `tags`, `get`, `set`, `pin`, `lock`,
    `log`). `set` only changes the HMI's editable fields, by the panel's
    rules (limits, whole steps, decimals, PIN levels, lockout, unlock
    timeout, audit).
- `xLabel`, `xCell` and `xCellScreen` (iDisplay `hmi/`): readings laid out in
  C++, a caption, value and unit a row, from variables, functions (isensor's
  interfaces) or tags.
- `xTagTable`: the application's variables as an `iTagSource`, with writes
  refused unless they fit the type exactly.
- `xHmi::checkPin()`, `pinSet()`, `itemText()`, `fieldAccepts()`,
  `layout()`, `source()` and `audit()`, so the shell keeps the panel's rules.
  `formatNumber()` is declared in `xFormat.h` for the labels and
  the shell; `xHmi::formatNumber()` still works.
- Tests: `terminal_test` (on a VT100 model), `shell_test` and `cell_test`.
  ([#51](https://github.com/cgriffis46/Claude-iTransport/pull/51))
- `mpl3115a2`: both mode (`mpl3115a2_both_mode`) and the altimeter's
  sea-level reference.
  - Both mode makes two one-shot measurements each period: the pressure
    (barometer mode), then the altitude (altimeter mode). The chip is in
    standby, so ALT is written on its own first, then OST, as Adafruit's
    library does. Each value is kept from its own measurement.
  - `setSeaLevelPressure(pa)` sets BAR_IN, in 2 Pa steps, 2..131070 Pa, e.g.
    to weather.gov's altimeter setting. It is written before the next
    measurement and again after every reset, which puts the chip's default
    back: 101326 Pa (29.92 inHg). `seaLevelPressure()` reads it.
  - `mpl3115a2_test` (60 checks): both mode, BAR_IN rounding, a runtime
    change, the rewrite after a reset, and the start-to-start period. The
    mock now reckons the altitude from BAR_IN with the datasheet's formula
    (from general knowledge). Three deliberate breaks are caught.
    ([#48](https://github.com/cgriffis46/Claude-iTransport/pull/48))

- `Stm32BxCan` and `xStm32BxCan` (`iCan/hw/stm32`): an STM32's own CAN
  controller (bxCAN: F1, F2, F4, F7, L4...) through ST's HAL CAN driver, as
  an `iCan`, so the L432KC and L476RG can be CAN nodes with just a
  transceiver.
  - `start()` computes the bit timing from PCLK1 (`bxcan::computeTiming`: the
    exact bit rate, the sample point nearest the one asked for, 8..25 TQ),
    then `HAL_CAN_DeInit`/`HAL_CAN_Init`. Every frame goes to FIFO 0, read in
    the RX interrupt straight into a 32 frame queue. The three TX mailboxes
    are filled by `main()`, in request order with `inOrder` (TXFP), else by
    identifier.
  - ESR is read every 10 ms for TEC, REC and the error state, and the HAL's
    state is checked. A failed HAL call is a fault, retried every second.
    Bus-off: automatic recovery (ABOM) off, mailboxes aborted,
    initialisation mode until `start()` or `autoRestart`.
  - `Stm32CanItCallbacks.cpp` holds the HAL callbacks, to be compiled into
    the application.
  - `bxcan_test` (61 checks, with `-DSTM32L4_HAL_DIR`) runs the driver over
    ST's real `stm32l4xx_hal_can.c` (v1.13.6), compiled as C++ on the PC
    against a simulated bxCAN whose registers see every access. It
    exchanges frames with simulated MCP2515s and with another bxCAN on the
    shared simulated bus (`test/sim/SimCanBus.h`, split out of
    `SimMcp2515.h`). 14 deliberate breaks of the driver are caught; one more
    turned out harmless. `bxcan_defs_test` (with
    `-DSTM32L4_CMSIS_DEVICE_DIR`) checks the 277 CAN defines copied into the
    test's stand-in device header against ST's `stm32l476xx.h`.
  - Compiled as C++14 for the L432 and the L476 against ST's L4 HAL and
    CMSIS-RTOS2 headers with no warnings: about 2.3 KB of code and 0.9 KB of
    RAM an instance, plus the HAL's CAN driver. Not run on a chip.
    ([#47](https://github.com/cgriffis46/Claude-iTransport/pull/47))

- `iCan/`, a new module: `iCan` (`inc/iCan.h`), a CAN controller as the
  application sees it (classic CAN 2.0B frames with 11 or 29 bit
  identifiers, remote frames, bit rate and sample point, normal,
  listen-only and loopback modes, error-active/warning/passive and bus-off,
  statistics), so an STM32's own bxCAN or FDCAN can be added behind it later.
- `mcp2515<TTransport>` and `xmcp2515` (CMSIS-RTOS2): the Microchip MCP2515
  over SPI, on an `iBlockTransport`, non-blocking on `SensorStateMachine`.
  - Startup: RESET, a presence check (CANCTRL's reset bits, as Linux's probe),
    the bit timing computed from the crystal (`oscHz`) for an exact bit rate
    with the sample point asked for, every frame accepted, RXB0 rolling over
    into RXB1, all read back, then the mode, waited for.
  - Running: INT (or a poll) reads CANINTF and EFLG in one transfer, each
    full RX buffer whole, and clears only the flags seen; it reads again
    until nothing is pending, so an edge-triggered INT is never stuck low.
    Frames go out of one TX buffer in the order sent, or of all three.
  - A health check every second reads the mode, TEC and REC: a chip that
    reset itself is configured again. Bus-off takes the chip off the bus
    (configuration mode with ABAT) until `start()`, or after
    `busOffRestartMs` with `autoRestart`; the chip's own recovery after
    128 x 11 recessive bits is not allowed.
  - Registers, instructions and timing from Microchip's datasheet DS21801E,
    checked against Linux's, Zephyr's and arduino-mcp2515's drivers.
  - `mcp2515_test` (116 checks): simulated MCP2515s (`test/sim/SimMcp2515.h`,
    byte-level SPI, the datasheet's register rules) on a simulated bus with
    arbitration, ACK, error counters and bus-off; over a bare transport and
    the real `SpiBlockTransport`. 14 deliberate breaks of the driver, each
    caught. `mcp2515_ref_test` (with `-DMCP2515_REF_DIR`) runs autowp's
    arduino-mcp2515 on the simulated chip, exchanging frames with this
    driver.
  - Compiled as C++14 for Cortex-M4F against ST's F4 HAL and CMSIS-RTOS2
    headers: about 5 KB of code and 1 KB of RAM an instance. Not run on a chip.
    ([#46](https://github.com/cgriffis46/Claude-iTransport/pull/46))

#### Changed
- CLAUDE.md and iDisplay's README: `xTerminal` has run in PuTTY on a real
  UART (the L432KC bring-up), not only against the test's VT100 model: the
  drawing, the log pane and Ctrl-L. The arrow keys and `xShell` haven't been
  tried there.
  ([#52](https://github.com/cgriffis46/Claude-iTransport/pull/52))
- `mpl3115a2`: the 5 s period runs from the start of one measurement to the
  start of the next, so the conversion no longer adds to it. On the L432KC
  bring-up it was 5.11 s (a Saleae capture).
  ([#48](https://github.com/cgriffis46/Claude-iTransport/pull/48))
- `mcp251x::computeTiming` picks, of the prescalers that make the bit rate
  exactly, the one whose sample point is nearest the one asked for, rather
  than the smallest. The results the tests check are unchanged.
  ([#47](https://github.com/cgriffis46/Claude-iTransport/pull/47))
- `AHT20` and `HTU21DF` now take a measurement every period start to start
  (`aht20_period_ms`, `htu21df_period_ms`, 1 s). They used to wait the
  period from when the last reading landed, so the conversion and the
  transfers added to it. On the L432KC board readings came 1106 ms and
  1111 ms apart; now they are 1000 ms apart.
  - The first measurement still comes a period after start-up.
  - A `StartMeasurement()` request still measures at once, and the period
    then runs from that measurement.
  - The tests now check that readings are exactly a period apart, including
    across the tick counter's wrap. The old drivers fail those checks.
- `lps35hw` (every 1 s) and `Si7021` (every 2 s) now measure start to start
  as well, in the same way.
  - Unchanged: the LPS35HW still takes a `startMeasurement()` request no
    sooner than `lps35hw_forced_ms` after the last reading.
  - Unchanged: an Si7021 heater change still starts the period over.
  - Their tests check the spacing the same way, including the LPS35HW
    measuring on its own at an ODR above 0.
- `bmp280` (every 1 s) measures start to start too. On the L432KC board its
  readings came 1211 ms apart; its test now checks them 1 s apart, including
  across the tick counter's wrap.
  ([#44](https://github.com/cgriffis46/Claude-iTransport/pull/44))
- `lsm303dlhc_accel` and `lsm303dlhc_mag` read every `period_ms` start to
  start. On the L432KC board the magnetometer's readings came 1003 ms apart
  and the accelerometer's 1005 ms (the accelerometer also waits for a fresh
  sample). The first reading still comes a period after start-up, and a
  `startMeasurement()` request still reads at once. The tests check readings
  exactly 100 ms apart, including across the tick counter's wrap; the old
  drivers fail those checks.
  ([#45](https://github.com/cgriffis46/Claude-iTransport/pull/45))

### 2026-10-18

#### Fixed
- `SHT31` now sends a break before its soft reset at start-up. A chip that
  kept its power while the MCU reset or was reflashed stays in periodic
  mode, and then refuses everything but break and fetch. On the L432KC
  board it refused the soft reset's second byte every 100 ms and never
  gave a reading.
  - The break's own answer is ignored, since an idle chip may refuse it.
  - Three new states (`sht31_init_break_state`,
    `sht31_wait_init_break_state`, `sht31_init_break_settle_state`) come
    before `sht31_error_state`, which is now number 40 (it was 37).
  - `SHT31_test`'s simulated chip now refuses other commands in periodic
    mode, as the board's did. A new test starts with the chip still in
    periodic mode (the old driver fails it), and with an idle chip that
    refuses the break.
  ([#43](https://github.com/cgriffis46/Claude-iTransport/pull/43))

([#41](https://github.com/cgriffis46/Claude-iTransport/pull/41))

#### Added
- `isensor/inc/SeaLevelBarometer.h`: any `Barometer`'s station pressure
  as the altimeter setting, the sea-level "barometer" figure weather
  services and station consoles show.
  - NOAA's formula in MADIS's form, from the station pressure and the
    elevation, and its inverse.
  - It wraps a barometer it doesn't own, and adds a calibration offset to
    the station pressure. `calibrateTo()` sets that offset from a
    reference reading, such as weather.gov's.
  - `baro::` holds the free functions and the Pa/inHg conversions.
  - `sea_level_barometer_test` checks it against WeeWX's
    `StationToAltimeter` and MetPy's `altimeter_to_station_pressure`.
- `isensor/inc/Hygrometer.h`: a pure interface for relative humidity, %RH.
- `isensor/bmp390`: a non-blocking driver for Bosch's BMP390 (and the
  BMP388), a `Barometer` and `Thermometer`, with `xbmp390` for CMSIS-RTOS2.
  - Forced measurements every `period_ms`, oversampling and IIR filter
    set at start-up, after a soft reset; Bosch's floating point
    compensation in doubles.
  - `bmp390_test` runs it against a simulated chip (absent and wrong
    chips, a refused reset, stuck and refused transfers, a stalled
    measurement, tick rollover, the RTOS sleeps).
  - `bmp390_ref_test` (with `-DBMP3_DIR`) runs Bosch's BMP3 Sensor API
    v2.0.6 on the same simulated chip for 2000 random cases: temperature
    identical, pressure within 0.00014 Pa, the same registers written.
  - Not run on a chip yet.

#### Changed
- `SHT31` in periodic mode fetches at the rate the chip measures
  (`fetchPeriodMs()`: 2000 ms at 0.5 mps down to 100 ms at 10 mps). It used
  to fetch every 2 s whatever the rate, so at 1 mps every other result was
  skipped (seen on the L432KC board).
  - A refused fetch (nothing new yet) is tried again a tenth of a period
    later, instead of a whole period later.
  - Each refusal lengthens the fetch period by 1 % (at most 6 %), and every
    32 good fetches in a row shorten it by 0.1 %, so a chip whose clock
    runs slow is followed.
  - `SHT31_test`'s simulated chip now measures on its own clock, from the
    rate command, with an optional skew. The test checks every rate, and a
    chip 3 % slow and 3 % fast.
  - `sht31_fetch_period_ms` is gone.
  ([#42](https://github.com/cgriffis46/Claude-iTransport/pull/42))
- `bme280` now implements `Barometer`, `Thermometer` and `Hygrometer`, and
  `SHT31` implements `Thermometer` and `Hygrometer`. The new getters
  (`getPressure()`, `getTemperature()`, `getHumidity()`) return the latest
  reading as a float, NAN until the first, and leave `newData()` alone.
  The existing `Get...()` calls are unchanged.

### 2026-10-17

#### Added
- Editable fields in the JSON-described HMI (`iDisplay/hmi`):
  - What can be a field: a `value`, `state` or new `choice` item with an
    `"edit"`. A value field needs `min`, `max` and `step`; any field may
    have an operator or engineer `level`.
  - On the panel: Enter picks a field, Enter edits it (asking for the
    level's 4 digit PIN first), Up/Down change it, and the full screen
    asks `Write X?` with No picked. Yes writes through the new
    `iTagSource::write()`, and the panel says `Written` or `Refused`.
  - Protection: three wrong PINs lock PIN entry for 60 s. An edit left
    alone for 30 s is dropped, and an unlock ends 2 min after the last
    key. Both times can be set in the JSON.
  - Every write goes to `xHmi::setAudit()`'s callback.
  - The generator refuses fields that can't work, such as Enter mapped
    on a screen with fields, a field on the last row, or limits that
    aren't whole steps.
  - The preview runs the same editing (in JavaScript) with the JSON's
    `samplePins`. It never writes to the device.
  - The example gains a settings screen.
  - Tests: `hmi_test`'s editing checks, and `hmi_render_test` comparing
    the page with the device for 2400 screens and 600 random key
    scripts. `xHmi` is now about 4.8 KB of code and 332 bytes of RAM
    (Cortex-M4).
  ([#50](https://github.com/cgriffis46/Claude-iTransport/pull/50))
- An HMI described in JSON, in `iDisplay/hmi`. Only display screens in this first version:
  - `hmi/tools/hmi_gen.py` (Python, stdlib only) checks the JSON strictly
    and writes const `xHmiLayout` tables (kept in flash) plus a preview
    page.
  - `xHmi` is an `xScreen` that draws the current screen with values read
    by name through an `iTagSource`, and moves between screens on key
    presses.
  - Items: fixed text, numbers (width, decimals, unit, alignment), on/off
    states and times.
  - The same JSON runs on an HD44780 character LCD or an SSD1306.
  - The generator rejects items that run off the display or overlap, keys
    that lead nowhere, characters the LCD can't show, more than 64 tags,
    and unknown keys.
  - `<name>_preview.html` embeds the JSON and draws the display dot by dot
    with the real 5x7 font. It has clickable and keyboard keys, editable
    sample values, and a Live mode that reads the device's
    `GET /api/tags?names=` (PLCTransport) when the page is served by it.
  - `idisplay_add_hmi()` runs the generator from CMake.
  - Example: `hmi/examples/plant.json`, three screens on a 20x4 LCD.
  - Tests:
    - `hmi_test`: the example cell by cell, formatting, missing tags, keys
      through `xGui`.
    - `hmi_render_test`: the page's drawing against the device's, for 900
      screens.
    - `hmi_gen_test`: the generator.
    - `hmi/test/hmi_preview_ui_test.cjs`: the page in headless Chromium.
  ([#40](https://github.com/cgriffis46/Claude-iTransport/pull/40))
- `xGuiTicker` (iDisplay `hw/freertos`): a periodic CMSIS-RTOS2 timer that
  posts `Refresh` to the GUI, for screens whose values nobody announces
  ([#40](https://github.com/cgriffis46/Claude-iTransport/pull/40)).

### 2026-10-13

#### Added
- A Bosch BME680 gas, pressure, temperature and humidity sensor driver,
  `isensor/bme680`: `bme680<TTransport>` on `SensorStateMachine` (and
  `xbme680` for CMSIS-RTOS2), non-blocking over any `ISensorTransport`, on
  I2C or 4-wire SPI (the driver switches the chip's SPI register pages).
  Forced mode with heater set-point 0 (temperature up to 400 C, 1 to
  4032 ms); the BME688 works too in that mode (its variant is read and its
  gas formula used). Gas resistance only when the chip flags it valid and
  the heater stable. Registers, calibration and the integer compensation
  from Bosch's BME68x Sensor API v4.4.8, with three changes: no shifts of
  negative values, the pressure's cubic term in 64 bits (Bosch's integer
  build overflows there and reads 2048 Pa low from about 107 kPa), and the
  BME688's gas resistance in 64 bits (no 100 ohm steps). Tested in
  `bme680_test` (a simulated chip behind a bare transport and the real
  `I2CTransport` and `SPITransport`) and, with `-DBME68X_DIR`, in
  `bme680_ref_int_test`/`bme680_ref_float_test`, which run Bosch's API and
  the driver against the same simulated chip for 2000 random calibrations,
  readings and settings. Not run on a chip
  ([#38](https://github.com/cgriffis46/Claude-iTransport/pull/38)).

#### Changed
- `isensor/bno085`: the BNO085's `xBNO085` (UART bytes into a FreeRTOS
  stream buffer, SHTP frames cut on 0x7E with 0x7D escapes and queued),
  moved here from cgriffis46/safeTransport, where it didn't belong. Code
  unchanged. New: its CMake target (`bno085_sensor`, built with
  `FREERTOS_INCLUDE_DIRS`) and `xbno085_test` (23 checks: framing,
  escapes, noise, oversize frames, a full queue and stream buffer, the
  framer task) on a FreeRTOS stand-in. Compiled as C++14 for Cortex-M4F
  against FreeRTOS 10.3.1's headers. Still a scaffold: no report parsing
  ([#39](https://github.com/cgriffis46/Claude-iTransport/pull/39)).

### 2026-10-12

#### Added
- A driver for ST's Teseo GNSS modules, `isensor/teseo`: `teseo<TTransport>`
  on any `iTransport` UART (and `xteseo` for CMSIS-RTOS2), for the
  Teseo-VIC3DA on ST's X-NUCLEO-GNSS2A1 board and the Teseo-LIV3F. NMEA
  through the shared `NmeaParser`; setup through ST's `$PSTM` commands
  (`Pstm.h`): the firmware version, then NMEA message list 0 read back
  (`$PSTMGETPAR,1201`/`1228`) and written only if it differs
  (`$PSTMCFGMSGL`, `$PSTMSAVEPAR`, `$PSTMSRR`, read back again), at most one
  save to the module's flash per attach. Commands and replies from ST's
  X-CUBE-GNSS1 package. Tested in `teseo_test` (87 checks, a simulated module
  with flash and RAM settings, reboots, refusals and lost replies). Not run
  on a module ([#37](https://github.com/cgriffis46/Claude-iTransport/pull/37)).
- `tools/saleae/saleae_log.py --rtc-edge`: from a Saleae capture of an RTC's
  SQW, its I2C bus and a GPS PPS while the seconds register is read quickly,
  finds which SQW edge the seconds tick on and how long after it (each tick
  bracketed by two reads, the brackets put against the nearest falling and
  rising edges and intersected), and the SQW's offset and drift against the
  PPS. Reads Logic 2 and Logic 1 I2C exports (7- or 8-bit addresses). Tested
  on made-up captures in `test_saleae_log.py`; the export formats are from
  memory of Saleae's documentation, to be checked against a real one
  ([#35](https://github.com/cgriffis46/Claude-iTransport/pull/35)).
- A DS1307 real-time clock driver, `isensor/ds1307`: `ds1307<TTransport>`
  on `SensorStateMachine` (and `xds1307` for CMSIS-RTOS2), non-blocking
  over any `ISensorTransport`, so it shares an I2C bus and its mutex with
  the other drivers. Reads the time once per `period_ms` in one transfer,
  `setTime()` in one write with read-back, `running()` (CH bit), the
  SQW/OUT pin, 12 hour mode read, date helpers to and from Unix time, and
  the 56 bytes of battery-backed RAM (`readRam()`/`getRam()`, `writeRam()`
  up to 32 bytes, each with a status). Tested in `ds1307_test` (a simulated chip behind a bare transport and
  the real `I2CTransport`) ([#34](https://github.com/cgriffis46/Claude-iTransport/pull/34)).
- A UDP responder in the W5500 driver: with `w5500_param_t::responder` and
  `responderPort` set, the socket below the service socket (6; 7 without
  it) is a UDP server on that port. Each request is handed to an
  `iUdpResponder` (`iNetTransport/inc/iUdpResponder.h`) in the driver thread
  as it is read, and the reply it writes in place is sent straight back to
  the request's source. The interface gets one socket fewer. The service
  socket's UDP states now take the socket they work on, so both share them.
  `w5500_stats_t` counts `udpRequests` and `udpReplies`. Tested in
  `W5500_test` (replies to each source in order, silent and oversized
  requests, DNS and TCP alongside, recovery after a bus failure, without
  the service socket, and not usable without buffers or a responder) ([#34](https://github.com/cgriffis46/Claude-iTransport/pull/34)).
- `NtpServer` in `iNetTransport/sntp`: a small NTP server (RFC 5905 server
  mode) as pure logic and an `iUdpResponder`. It reads the time from a
  `Clock` (an NTP timestamp, read on receive and again on transmit) and
  reports stratum, reference ID, reference time and a root dispersion that
  grows by the clock's drift since it was set (`setReference()`), or "not
  synchronised" until then. Only client-mode requests of versions 1 to 4
  are answered, so it can't be used to amplify. Tested in `NtpServer_test`,
  with the repository's `SntpClient` as the client ([#34](https://github.com/cgriffis46/Claude-iTransport/pull/34)).

#### Removed
- The "CIP facts" section of `CLAUDE.md` (notes taken from ODVA's CIP
  and CIP Safety specifications). It stays in the private PLCTransport and
  safeTransport repositories; this public one now only points there. Older
  versions of the file are still in this repository's history
  ([#36](https://github.com/cgriffis46/Claude-iTransport/pull/36)).

### 2026-10-11

#### Added
- `EspIdfUartTransport` (itransport `hw/esp32`): an `iTransport` on
  ESP-IDF's UART driver, for any ESP32. `write()` never waits: it queues
  the bytes for a writer task. A reader task hands received bytes to the
  sink. Checked against ESP-IDF v5.3.2's headers and built with it for
  the ESP32-C6 (safeTransport's Wi-Fi e-stop). Tested in `esp32_uart_test`
  behind stand-in ESP-IDF headers; not run on a chip.
  ([#33](https://github.com/cgriffis46/Claude-iTransport/pull/33))
- `PicoSpiBlockTransport` (itransport `hw/rp2040`): an `iBlockTransport`
  on the RP2040 / RP2350's SPI and DMA.
  - The header and the data go as two DMA transfers under one
    chip-select, and 0x00 is sent while reading.
  - With it the SX1262 driver runs on a Pico.
  - Tested in `pico_transport_test`, end to end with the SX1262 driver in
    `sx126x_pico_test`, and with Pico SDK 2.1.1 ([#31](https://github.com/cgriffis46/Claude-iTransport/pull/31)).
- A MeshCore node example for the RAK11310 (RP2040 + SX1262):
  `iRadio/examples/pico/rak11310_meshcore`, using the pins and settings
  MeshCore uses for this board. Not run on hardware ([#31](https://github.com/cgriffis46/Claude-iTransport/pull/31)).

- An SX1262 LoRa radio driver, `sx126x<TTransport>` in `iRadio/sx126x`
  (also the SX1268), with `xsx126x` for CMSIS-RTOS2.
  - It is a `lora::iLoRaRadio`, so the LoRaWAN MAC and the MeshCore node
    run on it unchanged. It talks over an `iBlockTransport`.
  - The board's pins (BUSY, NRESET, an RF switch) come through
    `sx126::iPins`. Board options: a TCXO on DIO3, DIO2 as the RF switch,
    DC-DC or LDO, RX boosted gain, the current limit and the maximum power.
  - The sync word is given as the SX1276's byte, so an RFM95 and an SX1262
    with the same value hear each other.
  - Commands and values come from Semtech's LoRaMac-node and RadioLib ([#30](https://github.com/cgriffis46/Claude-iTransport/pull/30)).
  - Tested in `sx126x_test` (275 checks) against a simulated SX1262 that
    shares the air with the simulated SX1276s:
    - the two kinds of radio talking both ways;
    - a LoRaWAN join and downlink;
    - MeshCore messages between an SX1262 node and an RFM95 node.
- Zephyr support:
  - `ZephyrSpiBlockTransport` (itransport `hw/zephyr`), an `iBlockTransport`
    on Zephyr's asynchronous SPI API, with its own host test
    `zephyr_spi_block_test`.
  - `ZephyrSx126xPins` (iRadio `hw/zephyr`).
  - A MeshCore node example for the RAK4631 (nRF52840 + SX1262) in
    `iRadio/examples/zephyr/rak4631_meshcore`, built against Zephyr v4.4.2.
  - None of it has run on hardware ([#30](https://github.com/cgriffis46/Claude-iTransport/pull/30)).
- `xTimeHHMM` and `xTimeHHMMSS` in iDisplay's GUI (`gui/inc/xTime.h`): a
  time of day shown as "HH:MM" or "HH:MM:SS" at a fixed column and row.
  `update(surface)` writes it there from a screen's `render()`; dashes
  until a time is set; `set()` refuses out-of-range values;
  `setFromSecondsOfDay()`; the separator can be changed, blanked to blink,
  or left out ("HHMM"). Tested in `gui_test`, including through the GUI
  task on a refresh ([#29](https://github.com/cgriffis46/Claude-iTransport/pull/29)).
- A Wi-Fi driver for Microchip's ATWINC1500 over SPI, in
  `iNetTransport/winc1500`: `winc1500<TTransport>`, an `iWifiDevice` for
  `xWifi`, non-blocking and written here. Microchip's host driver 19.5.2
  (BSD-3, in Arduino's WiFi101) is the protocol reference ([#28](https://github.com/cgriffis46/Claude-iTransport/pull/28)).
  - Start-up: reset (pin or register), SPI CRC off, the boot handshake,
    and the firmware's version and MAC; 19.5.0 or later is required.
  - Messages through the module's HIF, with RX-done flow control.
  - WPA2 and open networks, DHCP or a static address, RSSI, and rejoining
    by itself after the network goes away.
  - TCP clients and listening sockets (a module socket per port), and the
    module's DNS and time.
  - `WincProtocol.h` holds the numbers, printed from Microchip's headers
    for the ARM ABI (`test/ref/winc_numbers.c`).
  - Tests:
    - `test/sim/SimWinc1500.h`: a simulated module, answering the SPI
      byte by byte.
    - `Winc1500_test`: the driver against the simulator.
    - `WincRef_test` (with `WINC_REF_DIR`): Microchip's own driver run
      against the same simulator, and `WincProtocol.h` static_asserted
      against its headers.
    - `xNet_test`: `xWifi` over the driver, on real threads.
- The L432 bring-up firmware builds with the ATWINC1500
  (`-DBRINGUP_WINC=ON`) on SPI1 in the W5500's place. The log says why
  it stopped if it does ([#28](https://github.com/cgriffis46/Claude-iTransport/pull/28)).

#### Changed
- `PicoSPITransport`'s DMA engine is now `PicoSpiDma`, shared with
  `PicoSpiBlockTransport`, so both SPI transports use one DMA interrupt
  handler ([#31](https://github.com/cgriffis46/Claude-iTransport/pull/31)).
- The Pico simulation has SPI devices that follow chip-select
  (`sim::SpiStream`) ([#31](https://github.com/cgriffis46/Claude-iTransport/pull/31)).
- The radio thread loops (`xrfm95`, `xLoRaWanMac`, `xMeshNode`) turn their
  sleeps from ms into kernel ticks (`RadioOsTicks.h`). Zephyr's CMSIS-RTOS2
  counts 32768 ticks a second on the nRF52, so a 1 ms sleep had been no
  wait at all. Nothing changes at FreeRTOS's 1 kHz tick ([#30](https://github.com/cgriffis46/Claude-iTransport/pull/30)).
- The iRadio simulations share one air (`test/sim/SimAir.h`) for every
  simulated chip:
  - sync words are compared in the SX126x's two-byte form;
  - frequencies match within an eighth of the bandwidth ([#30](https://github.com/cgriffis46/Claude-iTransport/pull/30)).
- The bring-up firmware's build takes exactly one of `BRINGUP_ETH`,
  `BRINGUP_WIFI` and `BRINGUP_WINC`. `board_reset_pin()` drives PA3 ([#28](https://github.com/cgriffis46/Claude-iTransport/pull/28)).

#### Removed
- `safeTransport/`: moved to its own repository,
  [cgriffis46/safeTransport](https://github.com/cgriffis46/safeTransport),
  with its git history
  ([safeTransport#1](https://github.com/cgriffis46/safeTransport/pull/1)).
  - The networked e-stop and lockout/tagout, `ContactorOutput` and
    `UdpSafetyLink`, written on this branch, went with it; their entries
    are in that repository's CHANGELOG.
  - It builds against a checkout of this repository next to it.
  - CLAUDE.md and README.md here now point there; the CIP facts stay
    here too ([#32](https://github.com/cgriffis46/Claude-iTransport/pull/32)).
- `PLCTransport/` (the PLC tag database, the CIP tag codec and server,
  and the tags as JSON for the web server) moved, with its git history,
  to its own repository,
  [cgriffis46/PLCTransport](https://github.com/cgriffis46/PLCTransport)
  ([PLCTransport#1](https://github.com/cgriffis46/PLCTransport/pull/1)).
  There it builds its web part against this repository's iNetTransport.
  CIP Safety stays in safeTransport ([#31](https://github.com/cgriffis46/Claude-iTransport/pull/31)).

### 2026-10-10

#### Added
- A MeshCore node on the RFM95 in `iRadio/meshcore`: `meshcore::Node`
  over any `iLoRaRadio` hears and verifies adverts, reads group channels
  (text and data) and sends its own adverts and group packets by flood,
  with MeshCore's airtime budget and listen-before-talk; `MeshPacket`,
  `MeshCrypto`, `MeshIdentity` (Ed25519), `MeshMessages` and `xMeshNode`
  (CMSIS-RTOS2 loop). Checked against MeshCore's own code built on a PC ([#27](https://github.com/cgriffis46/Claude-iTransport/pull/27)).
- `iRadio/crypto`: `Sha256` and `HmacSha256`, and AES-128 decryption.
- `iRadio/third_party/monocypher`: Monocypher 4.0.2, vendored for Ed25519.
- `iLoRaRadio::channelBusy()` and `busy()`, implemented by `rfm95`.
- Tests `meshcore_crypto_test`, `meshcore_packet_test` and
  `meshcore_node_test`; `rfm95_test` covers the two new queries.
- A LoRaWAN 1.0.4 Class A end device in `iRadio/lorawan` (US915, The
  Things Network) ([#26](https://github.com/cgriffis46/Claude-iTransport/pull/26)):
  - `lorawan::Mac`: OTAA join (DevNonce saved before each request,
    JoinNonce checked, RP002 join backoff), unconfirmed and confirmed
    uplinks, downlinks in RX1 and RX2 timed from the TxDone interrupt,
    32-bit frame counters, the MAC commands (LinkADR, DutyCycle,
    RXParamSetup, DevStatus, RXTimingSetup, LinkCheck, DeviceTime) and
    ADR with its backoff. The session is kept in an `iSessionStore` the
    application provides.
  - `LoRaWanFrame` (frames, keys, MIC, encryption), `Region` and
    `RegionUS915` (sub-band 2 for TTN), `xLoRaWanMac` (the CMSIS-RTOS2
    loop), and `lora::iLoRaRadio`, which `rfm95` now implements.
  - Tests `lorawan_frame_test` (against the lora-packet library and
    LoRaMac-node's formulas) and `lorawan_mac_test` (a simulated TTN
    gateway and network server).
- An RFM95W / SX1276 LoRa radio driver and the AES used by LoRaWAN, in
  `iRadio` ([#25](https://github.com/cgriffis46/Claude-iTransport/pull/25)):
  - `rfm95/`: `rfm95<TTransport>` (non-blocking, header only) and
    `xrfm95` (CMSIS-RTOS2): transmit, RX single (a symbol timeout) and
    RX continuous, each request with its own frequency, spreading
    factor, bandwidth, coding rate, I/Q inversion and power; events
    stamped by the DIO interrupts in `iClock` ticks; faults and restart
    on a stuck TX, RX or bus. `SX1276Regs.h` and `LoRaPhy.h` (FRF,
    time on air, RSSI, SNR).
  - `lorawan/`: `Aes128` and `AesCmac` (RFC 4493), for the LoRaWAN
    Class A MAC that comes next.
  - Tests `rfm95_test` (simulated SX1276s sharing an air) and
    `aes_cmac_test` (FIPS-197 and RFC 4493 vectors).
- A debug log and debug pins for testing on hardware with a logic
  analyser ([#24](https://github.com/cgriffis46/Claude-iTransport/pull/24)):
  - `iTransport/itransport/inc/DebugLog.h`: text lines with a sequence
    number and the time on any `iTransport` UART, non-blocking (a ring
    filled under a short lock, so interrupts may log, and sent by
    `dbg::poll()`), dropped lines counted; debug pins through the port.
    `ITRANSPORT_DEBUG` (CMake) chooses 0 off, 1 faults, 2 events, 3
    trace; at 0 the macros are empty.
  - Hooks in `SensorStateMachine` (state changes and failures of every
    driver, `setDebugTag()`), `BusTransport` (transfers, failures in the
    interrupt, the transfer and interrupt pins), `ublox_gps` and
    `mtk3339` (configuration and module events) and `DualChannelLink`
    (faults and the partner's state).
  - `hw/stm32/inc/Stm32DebugPort.h`: HAL_GetTick, a PRIMASK lock and
    BSRR pins.
  - `tools/saleae/saleae_log.py`: turns Saleae Async Serial and digital
    CSV exports into one timeline, with dropped lines and faults marked.
  - Tests `debug_log_test` and `tools/saleae/test_saleae_log.py`.
- `isensor/mtk3339`: a MediaTek MT3339 GNSS module driver (Adafruit
  Ultimate GPS, GlobalTop PA6H/PA1616S, CDTop), on a UART. ([#23](https://github.com/cgriffis46/Claude-iTransport/pull/23))
  - `Pmtk.h`: PMTK314 (sentences), PMTK220 (output interval), PMTK300
    (fix interval) and GlobalTop's `$PGCMD,33` antenna report, built
    without printf.
  - `mtk3339<TTransport>` and `xmtk3339` (CMSIS-RTOS2): waits for each
    `$PMTK001` and reports a refusal or no answer while carrying on,
    configures again when the module announces a restart
    (`$PMTK010,001`), reads the antenna status (`$PGTOP` or `$PCD`), and
    invalidates the data when the module falls silent.
  - Host test `mtk3339_test` (a simulated module).
- `isensor/ublox_gps`: an NMEA 0183 parser and a u-blox GNSS receiver
  driver on a UART ([#22](https://github.com/cgriffis46/Claude-iTransport/pull/22)).
  - `NmeaParser`: byte at a time, checksum required, GGA, RMC, GLL, VTG,
    GSA, GSV and ZDA from any talker, NMEA 4.10 fields, position in
    1e-7 degrees with integer arithmetic, a sentence taken whole or
    not at all, no heap and no `strtod`.
  - `UbxProtocol.h`: UBX frames and checksum, ACK/NAK, and the
    configuration messages: UBX-CFG-MSG and UBX-CFG-RATE for u-blox 6
    to 8, UBX-CFG-VALSET for u-blox 9 and 10.
  - `ublox_gps<TTransport>` and `xublox_gps` (CMSIS-RTOS2): the
    interrupt fills a ring, `main()` parses; it chooses the sentences
    and rate, waits for each ACK, reports a NAK or no answer and carries
    on with the receiver's defaults, and invalidates the data and starts
    again when the receiver falls silent.
  - Host tests `nmea_parser_test` and `ublox_gps_test` (a simulated
    receiver).

#### Changed
- `Aes128.h` and `AesCmac.h` moved from `iRadio/lorawan/inc` to
  `iRadio/crypto/inc`; the CMake target `lorawan_crypto` is now
  `radio_crypto` ([#27](https://github.com/cgriffis46/Claude-iTransport/pull/27)).
- The SX1276 simulator raises ValidHeader while a packet arrives and
  takes radio ranges (`Air::inRange`) ([#27](https://github.com/cgriffis46/Claude-iTransport/pull/27)).
- `NmeaParser` moved from `isensor/ublox_gps` to `isensor/nmea`, shared
  by both GNSS drivers, with `ByteRing` (the interrupt-to-thread ring,
  taken out of `ublox_gps`) and its own test. It now gives a
  proprietary sentence's address and fields to the driver. ([#23](https://github.com/cgriffis46/Claude-iTransport/pull/23))
  `ublox_gps_test` took over the UBX framing tests.
- `CLAUDE.md`: `ublox_gps` is now in STM32_Static_Lib_Src's sync script
  and its iSensor projects' include paths, so that open item is gone. ([#23](https://github.com/cgriffis46/Claude-iTransport/pull/23))

#### Fixed
- `rfm95`: an RX single gave up as "stuck" on a packet that began inside
  its window but lasted more than 100 ms past it (a join accept at SF12
  is 412 ms); the deadline now allows for a 255 byte packet ([#26](https://github.com/cgriffis46/Claude-iTransport/pull/26)).

### 2026-10-09

#### Added
- `safeTransport/DualChannelLink`: the heartbeat link between the two
  MCUs of a safety relay, each MCU one channel (one loopback UART, one
  UART to its partner). It is a `SafeInput` for the partner's channel,
  used with `SafeDevice` next to the MCU's own loopback. Sent on a timer
  from boot whatever the partner does, so the two can't deadlock at
  startup waiting on each other. Sequence counter, sender id and CRC-S3
  catch silence, a stuck or replaying line, lost or corrupted frames, a
  partner reset and a link wired to itself; a one-way break trips both
  sides. The lower id is primary, for reporting only. ([#20](https://github.com/cgriffis46/Claude-iTransport/pull/20))
- `safeTransport`'s first host test, `dual_channel_link_test` (two
  simulated MCUs), built with `-DSENSOR_FW_BUILD_TESTS=ON`. ([#20](https://github.com/cgriffis46/Claude-iTransport/pull/20))
- Raspberry Pi Pico and Pico 2 transports in `iTransport/itransport/hw/rp2040/`,
  on the Pico SDK, non-blocking and with no RTOS needed. They run on the
  RP2040 and on the RP2350 (Arm or RISC-V cores), sizing their tables
  from the SDK's per-chip counts (16 DMA channels and 4 DMA interrupt
  lines on the RP2350):
  - `PicoI2CTransport`: an interrupt-driven state machine on the I2C
    controller's FIFOs, for register reads and writes (repeated start)
    and command-style chips, up to the full 33 bytes. A NACK fails the
    transfer; `checkDevice()` probes with a one byte read.
  - `PicoSPITransport`: DMA for both directions, finished by the DMA
    interrupt (any of the chip's DMA lines), with a GPIO chip-select.
  - `PicoUartTransport`: the `iTransport` byte stream, received from
    the UART interrupt into the sink and sent by DMA.
  - `PicoSyncTransport<TBus>`: an optional Pico `mutex_t` per bus for
    sharing it between the two cores, tried without waiting.
  - `SENSOR_FW_HARDWARE=RP2040` builds them as `PicoTransportLibrary`
    from a Pico SDK project.
  - `pico_transport_test` and `pico_transport_test_rp2350`: the
    transports, unchanged, over a simulation of the chip's I2C, SPI,
    UART and DMA behind stand-in Pico SDK headers, once as an RP2040
    and once as an RP2350. ([#19](https://github.com/cgriffis46/Claude-iTransport/pull/19))

#### Changed
- `README.md` rewritten: what iTransport is and why it helps (one driver
  across buses and boards, non-blocking transfers, shared-bus
  arbitration, small porting surface, failure handling, host testing),
  the interfaces and platforms, the modules built on it, how a driver is
  written, how to build and test, and that nothing has run on hardware. ([#21](https://github.com/cgriffis46/Claude-iTransport/pull/21))
- `CLAUDE.md` now carries the original sensor_fw design record: the
  working principles, the safeTransport and PLCTransport designs, the
  F207 safety relay's hardware and watchdog decisions, the CIP facts
  checked against the ODVA specs, and the open CIP Safety questions.
  It also notes that `CipSafeRelayUartLoopback.cpp` and itransport's
  `Stm32UartItCallbacks.cpp` both define the HAL UART callbacks. ([#20](https://github.com/cgriffis46/Claude-iTransport/pull/20))
- `CLAUDE.md`: the F207 is now planned as the central zone controller or
  PLC, with the safety relay possibly on a smaller STM32; the deleted
  `STM32F207ZG_SafeRelay` project was a blank template, to be recreated in
  its own repository. ([#20](https://github.com/cgriffis46/Claude-iTransport/pull/20))

#### Fixed
- `isensor` configures for microcontroller targets again: `pbmp280_driver`,
  the Linux BMP280 variant, is only built where POSIX threads exist,
  instead of failing the whole configure on toolchains without them. ([#19](https://github.com/cgriffis46/Claude-iTransport/pull/19))

### 2026-10-08

#### Added
- The web UI on SPI flash or an SD card, uploaded from a browser, so it
  can change without new firmware. ([#18](https://github.com/cgriffis46/Claude-iTransport/pull/18))
  - `iNetTransport/storage/`: `SpiNorFlash`, a SPI NOR flash driver over
    `iBlockTransport` (JEDEC ID and size, 4-byte addresses above 16 MB,
    block protection cleared, SST26 unlock, pages, 4 KB erase).
    `LittleFsNor` runs LittleFS on it with static buffers.
    `HttpLittleFsFiles` and `HttpFatFsFiles` (FatFs, for an SD card) serve
    the files and take uploads. `LITTLEFS_DIR` builds LittleFS, and
    `FATFS_DIR` builds the FatFs host test.
  - `http/HttpFileStore`: uploads arrive in pieces into a hidden
    `.name.part`, and the commit puts the file in place (atomically on
    LittleFS). A file being read is never replaced or removed under its
    reader. The store holds it closed to new readers until those reading
    it finish.
  - `http/HttpFileAdmin`: `/api/files` to list, upload (`PUT ?offset=`),
    commit (`POST ?size=`) and delete. It needs an admin session and the
    CSRF token, checks paths, enforces a size limit, waits for readers
    (or answers 503 with Retry-After), and audits every change.
    `httpFileAdminPage` (`/files.html`) is its page in the firmware.
  - `inc/iLock.h`: one mutex interface for the file systems, WebAuth and
    the TLS server.
  - Tests: `SpiNorFlash_test` (the driver against `test/sim/SimSpiNor.h`;
    LittleFS with power cuts at every write), `HttpFatFs_test` (FatFs on a
    RAM disk), `HttpFileAdmin_test`, and `StorageWeb_test` (uploads over
    HTTPS with curl, and `--serve` for `storage/test/files_ui_test.cjs` in
    Chromium). ([#18](https://github.com/cgriffis46/Claude-iTransport/pull/18))
- HTTPS and logins for the web server, for the STM32F207 on its own
  Ethernet.
  - `iNetTransport/tls/`: `MbedTlsServer`, a TLS 1.2 server on mbedTLS 3.6
    behind a new seam (`inc/iTls.h`), so `xHttpServer` gets HTTPS from
    `Config::tls` without seeing mbedTLS. It offers only ECDHE-ECDSA with
    AES-GCM or ChaCha20-Poly1305, uses X25519 or P-256 for the key
    exchange, and supports session tickets. The random generator and
    ticket keys are shared under a lock; the record buffers are taken
    from the heap per connection.
  - Also in `tls/`: `config/inet_mbedtls_config.h` (sized for the F207),
    `mbedtls.cmake` (mbedTLS built from `MBEDTLS_DIR`), `WebPassword`
    (PBKDF2-HMAC-SHA256), `TlsFreeRtos.h` (locks, and mbedTLS's heap on
    FreeRTOS), and `hw/stm32/src/TlsStm32Rng.cpp` (entropy from the MCU's
    RNG).
  - `http/WebAuth`: logins and sessions. Passwords are checked by hash; the
    session cookie is HttpOnly, SameSite=Strict and Secure; roles are
    viewer, operator and admin. Writes need a CSRF token and an
    acceptable Origin. Sessions expire when idle and after a maximum age.
    Repeated failures lock the user out, doubling each time. Timing
    doesn't reveal which user names exist, and logins are HTTPS-only by
    default.
  - `http/HttpJson` (top-level members of a small JSON body) and
    `http/HttpRedirect` (`HttpsRedirect`: port 80 sends browsers on).
  - `PlcTagWebApi` writes: `POST /api/tags/<name>`, for the configured
    role with the CSRF token, to allow-listed tags within their limits,
    each one audited. Values are checked against the tag's type, with
    64-bit integers exact. `readRole` can require a login to read. The
    built-in page gained a login and Set controls.
  - Tools: `tools/make_web_cert.sh` (your own certificate authority and
    device certificates, ECDSA P-256) and `tools/web_user.py` (WebUser
    entries).
  - Tests: `WebAuth_test` (54 checks), `Tls_test` (31: HTTPS over real
    sockets with curl and openssl s_client), the write checks in
    `PlcTagWebApi_test` (46 in all), and `PlcWebSecure_test` (17: end to
    end over HTTPS). The built-in page was driven in headless Chromium
    (`web/test/ui_test.cjs`, 17 checks; not in ctest). `Tls_test` and
    `WebAuth_test` pass under TSan and ASan/UBSan (mbedTLS built with
    them too), and `Tls_test` passed 16 runs four at a time.
  - Compiled for Cortex-M3 against the F2 HAL, FreeRTOS and lwIP headers:
    HTTPS with PBKDF2 is about 74 KB of flash. A connection took 24 KB of
    heap at its peak on a PC. Not run on an F207.
  ([#17](https://github.com/cgriffis46/Claude-iTransport/pull/17))
- The web server and clients on lwIP: `iNetTransport/sockets/`.
  - `SocketNetDevice`, an `iEthernetDevice` on a BSD socket API: lwIP's
    (`INET_SOCKETS_LWIP`; an STM32F207 with its own MAC, or an ESP32), or
    the operating system's. `xEthernet`, `xClient`, `xHttpServer`,
    `xHttpClient` and `xMqttClient` run on it unchanged. Sockets that
    listen on one port share one listening socket, so connections wait in
    its backlog. DNS and SNTP use `DnsClient` and `SntpClient` on a UDP
    socket of its own. It polls with one zero-timeout `select()`.
  - `hw/lwip/LwipNetif`: the link and address of an lwIP netif, DHCP
    included.
  - `NetSockets.h` undoes lwIP's `LWIP_COMPAT_SOCKETS` macros, which would
    otherwise rewrite `connect()` and `poll()` (found compiling with
    CubeMX-like options).
  - Host tests: `SocketNetDevice_test` (24 checks, real sockets, curl,
    DNS/SNTP simulated on loopback) and `Lwip_test` (18 checks, lwIP 2.2.1
    built for the PC, with `-DLWIP_DIR`). Both pass under ASan/UBSan, and
    `SocketNetDevice_test` also under TSan. Compiled for Cortex-M3 with
    lwIP's FreeRTOS port. Not run on an F207 or an ESP32.
  ([#16](https://github.com/cgriffis46/Claude-iTransport/pull/16))
- `http/HttpFiles`: the web UI from files instead of the firmware.
  `HttpStaticFiles` (index.html, types by extension, `.gz` when the
  browser takes gzip, `no-cache`, a fallback source, `..` refused) over
  `HttpFileSource`: `HttpStdioFiles` (`FILE*`) and `HttpMemoryFiles`.
  Host test `HttpFiles_test` (17 checks).
  ([#16](https://github.com/cgriffis46/Claude-iTransport/pull/16))
- `PLCTransport/web/`: the tag database as read-only JSON (`PlcTagWebApi`:
  `GET /api/tags`, `?names=`, `/api/tags/<name>`; every CIP elementary
  type, STRUCT as hex) and a built-in page that polls it
  (`PlcWebDefaultPage`). Values are copied under the registry's lock a few
  tags at a time and written out after it's released. Host tests
  `PlcTagWebApi_test` (18 checks) and `PlcWebServer_test` (8 checks, end
  to end over sockets, with curl and Python's JSON parser). PLCTransport gained
  `SENSOR_FW_BUILD_TESTS` and a README with the web security plan.
  ([#16](https://github.com/cgriffis46/Claude-iTransport/pull/16))
- HTTP/1.1 client in `iNetTransport/`, for a node sending its data out.
  - `HttpLexer` has a Response mode. It handles status lines, chunked
    bodies (decoded; extensions and trailers skipped), bodies that run to
    the close (`endOfInput()`), 1xx responses, and no body after HEAD
    (`expectNoBody()`) or for 204 and 304. New token types: `Status` and
    `Reason`.
  - `http/HttpClientProtocol`: `HttpUrl` (http and https URLs, ports,
    queries; fragments and user info refused), `httpWriteRequestHead()`,
    and `HttpResponseReader`. The reader is the lexer's sink. It reads the
    status, passes headers to a callback, and puts the body into a buffer
    (truncated, NUL-terminated if room) or streams it to a callback that
    can stop it. It also decides whether the connection can be kept.
  - `hw/freertos/xHttpClient`: `get()`, `post()` and `request()` on the
    caller's thread, with a timeout. It looks up names and keeps the
    connection alive. A GET on a kept connection that went stale is sent
    again, but a POST is not. Errors are reported by kind. It is 788
    bytes on a Cortex-M4 and allocates nothing. No TLS.
  - Host tests: `HttpClient_test` (45 checks) and `xHttpClient_test` (39
    checks, over the W5500 driver against a simulated HTTP server). Both
    pass under ASan/UBSan, and `xHttpClient_test` also under TSan; it
    passed 20 runs under load. Compiled for Cortex-M4 as C++14. Not run on
    hardware or against a real server.
  ([#16](https://github.com/cgriffis46/Claude-iTransport/pull/16))
- HTTP/1.1 web server in `iNetTransport/`, for GET, POST and the other
  methods, on either interface.
  - `http/HttpLexer`: cuts the request stream into fixed-size tokens
    (method, target, version, header name and value, body, end), a byte at
    a time, so a request can arrive in any pieces. It checks the syntax
    and frames bodies by Content-Length. When the token queue is full it
    stops and resumes.
  - `http/HttpConnection`: a state machine that builds each request from
    the tokens into one buffer per client. It routes the request
    (`HttpRoutes`: exact paths and prefixes, HEAD to GET, 404 and 405 with
    Allow) and makes sure it is answered. It also answers malformed,
    oversized and unsupported requests itself (400, 408, 413, 414, 417,
    431, 501, 505). It handles keep-alive, pipelining, HTTP/1.0 and
    `Expect: 100-continue`.
  - `http/HttpRequest` (decoded path, query, headers, body, `param()` for
    queries and urlencoded forms) and `http/HttpResponse` (`send()`, or a
    streamed `begin()`/`write()`/`printf()`, sent chunked to HTTP/1.1
    clients).
  - `hw/freertos/xHttpServer`: a daemon thread that accepts and creates a
    thread for each client. That thread lexes into a FreeRTOS queue,
    parses and runs the handlers. It handles idle and request timeouts,
    up to `maxClients` at once, 503 when no thread can be created, and a
    `stop()` that ends every thread.
  - Host tests: `Http_test` (52 checks) and `xHttp_test` (43 checks, real
    threads over the W5500 driver, simulated browsers on the chip's far
    end). `xHttp_test` passes under ASan/UBSan and TSan and passed 20
    runs under load. Compiled for Cortex-M4 as C++14. Not run on
    hardware or against a real browser.
  - The FreeRTOS host stand-in (`test/stub`) gained `xTaskCreate` (a
    std::thread), `vTaskDelete`, counting semaphores and `xQueueReset`.
  ([#16](https://github.com/cgriffis46/Claude-iTransport/pull/16))
- MQTT 3.1.1 client in `iNetTransport/`, QoS 0 and 1, no TLS.
  - `mqtt/MqttClient`: the protocol as pure logic, allocating nothing.
    It covers CONNECT (credentials, will, keepalive, clean session),
    publish, subscribe and unsubscribe, keepalive with PINGREQ, and
    timeouts for CONNACK and PINGRESP. Unacknowledged QoS 1 messages are
    kept and resent with DUP after a reconnect, including ones published
    while disconnected. Subscriptions are sent again after a reconnect.
    The decoder streams input and skips packets too big for its buffer.
  - `hw/freertos/xMqttClient`: the client on any `xNetInterface`
    (`xEthernet`, `xWifi`). Its own thread looks the broker up, connects
    and reconnects with backoff. Publishing from any thread goes straight
    out under the session's mutex, and a QoS 1 publish can wait for its
    ack. Received messages go to a FreeRTOS message buffer for a blocking
    `receive()`, or to a callback.
  - Host tests: `MqttClient_test` (45 checks) against
    `test/sim/SimMqttBroker.h`, and `xMqtt_test` (80 checks) on real
    threads over the W5500 driver, with `SimW5500` handing its TCP
    connections to the broker. Both pass under ASan/UBSan and TSan, and
    `xMqtt_test` passed 20 runs under load. Compiled for Cortex-M4 as
    C++14. Not run on hardware or against a real broker.
  - The FreeRTOS host simulation (`test/stub`) gained recursive mutexes,
    binary semaphores, message buffers, `pvPortMalloc` and
    `xTaskGetCurrentTaskHandle`. `SimW5500` gained `onTcpConnect` and
    `onTcpSend` hooks.
  ([#15](https://github.com/cgriffis46/Claude-iTransport/pull/15))
- `iRadio/`: a new module for radios, starting with a receiver for the
  Davis Vantage Pro2 / Vue ISS on an RFM69 (SX1231).
  - `davis_protocol`: the US, AU, EU and NZ hop tables, exact transmit
    intervals, bit reversal, the Davis CRC (direct and repeated),
    `decode()` for every known message type, `DavisSchedule` (which
    channel to listen on and until when, for up to eight stations, with
    discovery, missed-packet tracking and loss after 50 misses) and
    `DavisWeather` (a station's latest readings and rain total).
  - `davis_rfm69<TTransport>`: the receiver as a non-blocking state
    machine. Checks the chip version, configures it for Davis, reads the
    sync word back, retunes per the schedule, and reads PayloadReady from
    DIO0 or by polling.
  - `xdavis_rfm69`: the receiver in its own FreeRTOS task. Packets go out
    through a queue, text lines through a stream buffer, and commands come
    in through a queue. DIO0 wakes the task through a task notification.
  - Host tests: `davis_test`, `davis_rfm69_test` (against a simulated
    RFM69 and ISS stations with real airtime) and `xdavis_rfm69_test`
    (over a single threaded FreeRTOS stand-in). Compiled for Cortex-M4F
    and Cortex-M0+ against the FreeRTOS V11.1.0 headers. Not run on
    hardware.
  ([#14](https://github.com/cgriffis46/Claude-iTransport/pull/14))
- `iClock` (itransport): a free running counter to time things by, readable
  from an interrupt. `Stm32RtcClock`: the STM32 RTC as one, from its
  calendar and subsecond counter on the LSE crystal (`PREDIV_S + 1` ticks
  a second), and `timestamp()` for the RTC's timestamp unit. Host test
  `stm32_rtc_clock_test` against a simulated RTC; compiled against ST's
  HAL headers for the F407, L432 and L476
  ([#14](https://github.com/cgriffis46/Claude-iTransport/pull/14)).
- The Davis receiver timed by a clock: `davis_rfm69::setClock()` (the
  schedule then counts in the clock's ticks), `onDio0At()` /
  `onDio0FromISRAt()` for a time latched in hardware (DIO0 on RTC_TS),
  `DavisPacket::rxTicks`, `DavisSchedule::shift()` and `expired()`. A clock
  set while running is seen against the RTOS tick and the schedule moved
  with it; an unexplained jump makes it start over. In the host test, with
  the CPU clock 1 % fast, 1 % of packets are received on the RTOS tick and
  all of them on the RTC
  ([#14](https://github.com/cgriffis46/Claude-iTransport/pull/14)).
- `SPITransport::setAddressBit()`: `AddressBit::WriteHigh` for chips that
  set bit 7 of the address to write (Semtech SX1231 / RFM69, SX127x).
  `ReadHigh`, the old behaviour, stays the default. Five new checks in
  `itransport_test`
  ([#14](https://github.com/cgriffis46/Claude-iTransport/pull/14)).
- `iDisplay/hd44780`: a non-blocking HD44780 character LCD driver (16x1
  up to 40x2 and 20x4) behind an I2C port expander, the PCF8574 board or
  Adafruit's MCP23008 backpack, with `xhd44780` for CMSIS-RTOS2. It is an
  `iTextSurface` and an `iDisplayDevice`, so the GUI runs on it
  unchanged. It sends only the characters that changed, keeps the
  datasheet's power-up, reset and clear waits, and recovers by itself,
  custom characters included. Backlight, display on/off and eight custom
  characters. Host test with 39 checks against a simulated LCD that
  flags timing and E-edge setup violations
  ([#13](https://github.com/cgriffis46/Claude-iTransport/pull/13)).
- `iTextSurface::showEditCursor()`: `xTextField` marks the cell it is
  editing, which a character LCD shows with its blinking cursor, as it
  cannot draw inverse
  ([#13](https://github.com/cgriffis46/Claude-iTransport/pull/13)).
- `iDisplay`: long press and auto-repeat buttons. `xButtonConfig` makes a
  button plain, long press (a short press is `Pressed` on release, a long
  one is `Held`, never both) or auto-repeat (`Pressed`, then `Repeat`
  while held). `xGuiButtonGroup` runs the periodic CMSIS-RTOS2 timer that
  posts `Held` and `Repeat` to the GUI's queue. Menus and fields step on
  `Repeat`, and holding Enter is back in a menu and cancel in a field.
  `gui_test` now has 128 checks
  ([#13](https://github.com/cgriffis46/Claude-iTransport/pull/13)).
- `iDisplay/`: a new module for displays and a GUI to run on them.
  - `display_core`: `iTextSurface` (a grid of character cells, so the
    same menus run on a graphic or character display), `MonoCanvas` (a
    1 bit frame buffer in the SSD1306 page layout with pixels, lines,
    rectangles and text), a 5x7 font with a degree sign, and the
    `iDisplayDevice` interface.
  - `ssd1306/`: a non-blocking SSD1306 128x64 / 128x32 driver on
    `SensorStateMachine`, over I2C (`ssd1306`) or 4-wire SPI with a D/C
    pin (`ssd1306_spi`), and `xssd1306` for CMSIS-RTOS2. It sends only the
    pages that changed, and powers up again and repaints by itself
    after a failure. Host test with 47 checks.
  - `gui/`: `xScreen`, `xGuiCore` (the screen stack), `xMenu` /
    `xMenuScreen`, `xYesNoField`, `xChoiceField`, `xTextField` and
    `xButton` (debounce, safe in an interrupt), ported from the
    `xDisplay` classes in FeatherM0_Davis_ISS_Ethernet. Fixed on the
    way: menu scrolling, submenus, text field bounds, and the release
    check of two of the buttons.
  - `hw/freertos/`: `xGui`, the GUI task, and `xGuiButton`
    (CMSIS-RTOS2). Buttons only post to a one-event queue, and the task
    only acts on events from it. Host test with 86 checks over a
    simulated queue.
  - Compiled for Cortex-M4 and Cortex-M0+ with `arm-none-eabi-g++ 13.3`
    (`-std=gnu++14 -fno-exceptions -fno-rtti`). Not run on hardware.
  ([#13](https://github.com/cgriffis46/Claude-iTransport/pull/13))
- `iNetTransport/dns/DnsClient`: a DNS client written as pure logic, for
  one A-record lookup at a time. It checks the reply's ID and question,
  follows CNAMEs and retries three times over 10 s. Host test with 27
  checks
  ([#12](https://github.com/cgriffis46/Claude-iTransport/pull/12)).
- `iNetTransport/sntp/SntpClient`: an SNTP client written as pure logic.
  It checks a random nonce, rejects kiss-o'-death and unsynchronised
  servers, halves the round trip and handles the 2036 rollover. Host test
  with 22 checks
  ([#12](https://github.com/cgriffis46/Claude-iTransport/pull/12)).
- `xNetInterface::resolve()` (DNS, sleeping for the answer; `"a.b.c.d"`
  answered at once), `syncTime()`, `timeValid()` and `unixTimeMs()`. The
  time is set as soon as there is an address and kept by re-syncing every
  `Config::ntpIntervalMs` (an hour by default). It uses the NTP server
  DHCP names, else `Config::ntpServer` (`pool.ntp.org`)
  ([#12](https://github.com/cgriffis46/Claude-iTransport/pull/12)).
- `iNetDevice::resolve()` / `requestTime()`, and
  `iNetDeviceHost::resolved()` / `timeReceived()`. The W5500 driver runs
  DnsClient and SntpClient on its UDP service socket. The ESP-AT driver
  uses the module's `AT+CIPDOMAIN` and SNTP (`AT+CIPSNTPCFG`,
  `AT+CIPSNTPTIME?`)
  ([#12](https://github.com/cgriffis46/Claude-iTransport/pull/12)).
- DHCP asks for and keeps the network's NTP server (option 42), in the
  new `NetConfig::ntp`. `IpAddress::parse()` and `format()`
  ([#12](https://github.com/cgriffis46/Claude-iTransport/pull/12)).
- Bring-up firmware: a DNS lookup and the time after the address, UTC on
  the stats line, and an RFC 868 time service on TCP 37. `net_bringup.py`
  compares the board's clock with the PC's
  ([#12](https://github.com/cgriffis46/Claude-iTransport/pull/12)).

#### Changed
- `HttpStaticFiles` takes up to three sources, tried in order, so storage
  can come before the built-in pages. It refuses hidden paths (any part
  starting with `.`), where uploads in progress are kept, so `/..a` is
  now refused too. ([#18](https://github.com/cgriffis46/Claude-iTransport/pull/18))
- `WebAuth::Lock` and `MbedTlsServer::Lock` are now `iLock`, and
  `TlsFreeRtosLock` is an `iLock`. Code that derives from either still
  builds. `inet_http` puts `iNetTransport/inc` on the include path for
  it. ([#18](https://github.com/cgriffis46/Claude-iTransport/pull/18))
- `xHttpServer::Config::tls`: HTTPS. With it, the client thread does the
  handshake first. `Stats::tlsFailures` counts failed handshakes, and
  `HttpRequest::secure()` says a request came over TLS
  (`HttpConnection::setSecure()`).
  ([#17](https://github.com/cgriffis46/Claude-iTransport/pull/17))
- `PlcTagRegistry::snapshot()`: copies tags out under the lock (by page or
  by name, without making a `std::string`), for code that mustn't hold the
  lock while it works.
  ([#16](https://github.com/cgriffis46/Claude-iTransport/pull/16))
- `HttpRoutes::on()`, the same as `add()`, so route-adding code takes an
  `xHttpServer` or an `HttpRoutes`.
  ([#16](https://github.com/cgriffis46/Claude-iTransport/pull/16))
- The STM32L432KC bring-up firmware builds one network interface, the
  W5500 or the ESP module: `BRINGUP_ETH` and `BRINGUP_WIFI` both on (or
  both off) now stops the build. An L432 board has one interface. One
  leaves about 15 KB of RAM free beyond the 34 KB heap; both left 10 KB.
  ([#16](https://github.com/cgriffis46/Claude-iTransport/pull/16))
- `xNetInterface::toTicks()` is public, for classes built on an interface
  such as `xMqttClient` ([#15](https://github.com/cgriffis46/Claude-iTransport/pull/15)).
- `iDisplay`: `kDegreeChar` moved from `Font5x7.h` to `iTextSurface.h`,
  as every surface uses it
  ([#13](https://github.com/cgriffis46/Claude-iTransport/pull/13)).
- W5500: socket 7 is now a UDP service socket for DHCP, DNS and SNTP,
  open whenever it is kept back, with a static address too.
  `w5500_param_t::dhcp` is now `serviceSocket`, `dhcpSeed` is now `seed`,
  and `w5500_dhcp_socket` is now `w5500_service_socket`
  ([#12](https://github.com/cgriffis46/Claude-iTransport/pull/12)).
- `iNetDevice` has two more pure virtual functions, so a chip driver
  written outside this repository needs `resolve()` and `requestTime()`.
  They may simply return false
  ([#12](https://github.com/cgriffis46/Claude-iTransport/pull/12)).

### 2026-10-07

#### Added
- `CHANGELOG.md`, and a rule in `CLAUDE.md` to keep it up to date with
  every change ([#11](https://github.com/cgriffis46/Claude-iTransport/pull/11)).
- `CLAUDE.md`: the layout, how drivers are written and tested, build
  commands, the related STM32_Static_Lib_Src libraries, history and
  open items ([#10](https://github.com/cgriffis46/Claude-iTransport/pull/10)).
- `isensor/mmc56x3/`: non-blocking driver for the MEMSIC MMC5603 /
  MMC5633 magnetometer, with one-shot and continuous modes, set/reset
  coil pulses, the bandwidth, a temperature reading, and an
  `xmmc56x3` FreeRTOS variant. Host test with 40 checks
  ([#9](https://github.com/cgriffis46/Claude-iTransport/pull/9)).
- `isensor/lsm303dlhc/`: non-blocking drivers for the ST LSM303DLHC.
  `lsm303dlhc_accel` runs 12 bit with block data update; `lsm303dlhc_mag`
  checks the "H43" ID and reports an overflowed axis as NAN. The two
  halves are separate I2C devices and can share a bus. `x*` FreeRTOS
  variants. Host test with 47 checks
  ([#9](https://github.com/cgriffis46/Claude-iTransport/pull/9)).
- `iNetTransport/` (from the inet work,
  [#7](https://github.com/cgriffis46/Claude-iTransport/pull/7)):
  - `iNetDevice`: the seam between a network chip driver and the
    interface on it.
  - `xNetInterface`, `xEthernet`, `xWifi`, `xClient` for FreeRTOS: a
    driver thread, a queue inbox, per-socket stream buffers, and event
    groups to sleep on with timeouts.
  - `w5500<TTransport>`: non-blocking WIZnet W5500 driver (SPI), with
    TCP client and server, the INT pin or polling, and recovery from
    bus failures.
  - `espat<TTransport>`: ESP32/ESP8266 ESP-AT Wi-Fi driver over a UART,
    with multiple links, passive receive and rejoin after a module
    reboot.
  - `dhcp/DhcpClient`: a DHCP client written as pure logic, run by the
    W5500 driver on socket 7.
  - An echo server example and bring-up firmware for the STM32L432KC,
    and host tests on simulated chips and a FreeRTOS simulation.
- itransport: `iBlockTransport`, `SpiBlockTransport` and
  `Stm32HalSpiBlockTransport` for block transfers of any length under
  one chip select (DMA when available), and `HAL_SPI_RxCpltCallback` in
  `Stm32SpiItCallbacks.cpp` ([#7](https://github.com/cgriffis46/Claude-iTransport/pull/7)).

#### Changed
- The PLC tag database (`PlcTagRegistry`, `PlcTagDescriptor`,
  `PlcDataType`, `PlcMutex`), `CipFrame`, `CipTagMessageCodec` and
  `CipTagTcpServer` moved from `safeTransport/` into a new top-level
  `PLCTransport/`. It has its own CMake build, and
  `PLC_MUTEX_USE_CMSIS_RTOS2` is now an option
  ([#8](https://github.com/cgriffis46/Claude-iTransport/pull/8)).
- Folders renamed without their date suffixes: `iTransport_20261006`
  is now `iTransport`, and `safeTransport_20261004` is now
  `safeTransport` ([#6](https://github.com/cgriffis46/Claude-iTransport/pull/6)).
- `isensor/` and all the sensor driver folders moved to the top of the
  repository. `isensor` builds on its own and adds itransport from
  `ITRANSPORT_DIR`
  ([#4](https://github.com/cgriffis46/Claude-iTransport/pull/4)).
- Each sensor driver's member definitions moved from its header into
  `src/<Name>.tpp`, which the header includes at its end. The code is
  unchanged ([#3](https://github.com/cgriffis46/Claude-iTransport/pull/3)).
- Every folder has its own `CMakeLists.txt`.
  `SENSOR_FW_HARDWARE=HOST`, `ITRANSPORT_BUILD_WIRINGPI` and
  `SENSOR_FW_BUILD_TESTS` were added, so the host tests run under
  `ctest`. `STM32_PROJECT_INCLUDE_DIR` was added for the CubeMX `main.h`
  that the STM32 transports include
  ([#2](https://github.com/cgriffis46/Claude-iTransport/pull/2)).
- `safeTransport` now builds against itransport instead of its own
  copies of the transports, with a new `CMakeLists.txt` for the safety
  code ([#2](https://github.com/cgriffis46/Claude-iTransport/pull/2)).

#### Removed
- `archive/` and the `STM32F207ZG_SafeRelay` STM32CubeIDE project. Both
  are still in git history
  ([#5](https://github.com/cgriffis46/Claude-iTransport/pull/5)).
- Duplicate files in `safeTransport`: the 38 that matched the archive
  exactly, and the older `iTransport.h`, `Stm32HalUartTransport` and
  `Stm32UartItCallbacks.cpp`
  ([#2](https://github.com/cgriffis46/Claude-iTransport/pull/2)).

#### Fixed
- 16 files that the CMake build expects but the 2026-10-06 import left
  out were restored from the archive: `SensorBase`, `BMP280Sensor`,
  `Barometer`, `Altimeter`, `Thermometer`, `xBMP280`, `pBMP280`,
  `IFileTransport` and `WiringPiTransport.h`
  ([#2](https://github.com/cgriffis46/Claude-iTransport/pull/2)).

### 2026-10-06

#### Added
- The reorganised itransport, imported from the iTransport project
  chat ([#1](https://github.com/cgriffis46/Claude-iTransport/pull/1)):
  - `BusTransport`, with `I2CTransport` and `SPITransport` built on it.
  - `FreeRtosTransport<TBus>`, which replaces `FreeRtosI2CTransport`.
  - `OneWireUartTransport`, and STM32 HAL transports for UART and
    1-Wire.
- `SensorStateMachine` and 11 non-blocking sensor drivers as class
  templates over their transport: AHT20, BME280, BMP280, DS18B20,
  HMC6352, HTU21DF, LPS35HW, MPL3115A2, PM25, SHT31 and Si7021. Each has
  an `x*` FreeRTOS variant and a host test
  ([#1](https://github.com/cgriffis46/Claude-iTransport/pull/1)).

### 2026-10-04

#### Added
- `safeTransport_20261004`: the Safe interface, safety devices and
  zones, CIP Safety placeholders, the PLC tag registry and CIP tag
  server, CAN and UART safety transports, and the
  `STM32F207ZG_SafeRelay` CubeIDE project.
- `README.md`.

#### Changed
- The first iTransport code moved into `archive/iTransport_20261004`.

### 2026-08-18

#### Added
- First iTransport code: `ISensorTransport`, `I2CTransport`,
  `SPITransport`, STM32/Arduino/WiringPi/KR260 transports, `SensorBase`,
  and the BMP280 driver with its FreeRTOS (`xBMP280`) and POSIX
  (`pBMP280`) variants. The MIT `LICENSE` was added on 2026-08-21.
