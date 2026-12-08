# ST's WiFi_HTTP_Server with its ISM43362 traffic traced

ST's own example for the B-L475E-IOT01A (STM32CubeL4,
`Projects/B-L475E-IOT01A/Applications/WiFi/WiFi_HTTP_Server`), built
unchanged. Every command it sends the Wi-Fi module and every answer goes to
USART1, the ST-LINK's virtual COM port, with the time. The log is the
reference that `eswifi::Ism43362` (our driver) is compared with: the same
board, the same module and firmware, ST's command order and timing.

No logic analyser is needed. The trace is linked in with `-Wl,--wrap`
(`trace.c`), so ST's files are compiled as they ship. None of them is copied
here: they come from your STM32CubeL4 package.

## Build

Requirements: CMake 3.20 or later, an `arm-none-eabi-gcc` (xPack GCC 14 was
used here), and the STM32Cube MCU package for the L4, which CubeMX or CubeIDE
installs in `~/STM32Cube/Repository`. A git clone of STM32CubeL4 works too,
with its submodules (built here from a clone of its `master`, 2026-12-08).

The network comes from the bring-up's git-ignored
`../b_l475e_iot01a_bringup/Core/Inc/wifi_secrets.h`, or from
`-DWIFI_SSID=... -DWIFI_PASS=...`.

```bash
cmake -S . -B build -G "Unix Makefiles"
```

```bash
cmake --build build
```

To name the package yourself, add `-DSTM32CUBE_L4_DIR=<path>/STM32Cube_FW_L4_V1.x.y`
to the first command. Each part can also be given on its own: `STM32_HAL_DIR`,
`STM32_CMSIS_DIR`, `STM32_DEVICE_DIR`, `ST_BSP_DIR` and `ST_WIFI_APPS_DIR`.

The build writes `build/st_wifi_http_trace.bin` and `.hex`: about 36 KB of
flash. ST's linker script gives 64 KB of SRAM1 to its heap and 26 KB to its
stack, so the trace's 8 KB ring sits in SRAM2.

The `.bin` contains your network's passphrase, as the bring-up's does. Don't
share it.

## Run

1. Drag `st_wifi_http_trace.bin` onto the board's ST-LINK drive.
2. Open the ST-LINK's COM port at 115200 8N1 in PuTTY, with logging to a
   file. Press the black reset button so the log starts at the beginning.
3. ST's banner shows the module's firmware and its address. ST's
   "Connecting to MySSID , MyPasswd" line shows ST's placeholders; the trace's
   `[trace] joining "..."` line names the network actually joined.
4. Open `http://<address>/` in a browser on the desktop, then on the phone,
   and use both for a few minutes: reload, the LED's radio buttons and Submit, both at once.
   ST serves one connection at a time, and that is what we want to see.
5. Send the log file.

## Reading the log

```
   12.345 > P?                                  a command (up to its "\r")
   12.347 < |0.0.0.0,0,0,...|OK|>  [2 ms, 40 B] the answer, how long
                                                ReceiveData took (most of it
                                                waiting for READY to rise),
                                                and the bytes read
   12.450 > S3=0512 +512 B "HTTP/1.0 200 OK|..."  a send: its data's start
   12.500 ! answer to P? failed (-1) after 3000 ms  ST's I/O gave up
```

- CR LF in an answer shows as `|`, other unprintable bytes as `.`. The
  module's 0x15 padding is trimmed (the byte count still includes it).
- `(waited for READY)`: SendData waited more than 1 ms for the module to be
  ready for the command.
- R0 answers and S3 data show their first `TRACE_DATA_BYTES` (48) bytes
  (the browser's requests and ST's page).
- `[trace: N lines dropped]`: the 8 KB ring was full (the UART sends about
  11.5 KB/s) and N whole lines were lost before this one.
- ST's own `printf` lines go through the same ring, in order.

Never written: C2's passphrase (`C2=(hidden)`), and C?'s answer, which holds
it.

## What to look for

- What ST sends after a served connection (`P5=10`, then at once `MR` and `P?`
  in `ES_WIFI_WaitServerConnection`'s loop), and how long each answer takes.
- What `P?`, `MR` and `R0` answer when a second browser is waiting, and what
  `R0` answers when the browser closes.
- Whether the module ever stops answering (a `! answer ... failed` line).
  ST's code has no reset for that: the trace shows where it stuck.

## Not verified

Built here against STM32CubeL4's sources; not run on the board. ST's example
is as ST ships it, including its limits: one connection at a time, HTTP/1.0,
the page built per request.
