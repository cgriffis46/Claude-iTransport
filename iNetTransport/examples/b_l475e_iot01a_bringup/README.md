# b_l475e_iot01a_bringup: the B-L475E-IOT01A's QSPI flash, Wi-Fi, web HMI, data log (and AWS IoT)

First the board's QSPI flash (a Macronix MX25R6435F, 8 MB, on QUADSPI): the
chip's JEDEC ID, quad mode, high-performance mode at 40 MHz, then LittleFS
on the whole chip (with `-DLITTLEFS_DIR`) and a boot counter in `boot.cnt`.
Then it brings up the board's Wi-Fi module (an Inventek ISM43362, eS-WiFi, on SPI3)
on FreeRTOS, one step at a time, and says on the log what each step found:
the module (reset, prompt, firmware, MAC), joining the network, the address
the module's own DHCP got, a DNS lookup, then the echo service on port 7 for
`iNetTransport/tools/net_bringup.py` and the web HMI on port 80: iDisplay's
HMI page for `hmi/bringup.json` (the board's uptime and heap, the Wi-Fi's
link, RSSI and traffic, the flash's start count and use, the web server's
own counters), served from LittleFS on the QSPI flash, its values live from
`GET /api/tags`. Alongside: the board's HTS221 (temperature, humidity) and
LPS22HB (pressure) on I2C2, the RTC set from the Date header of an HTTP answer
(the module gives no time), and a data log, a record a minute in a CSV file a
day on the flash, listed at `/logs` and downloaded from the board.

```
CsvDayLog (datalog.cpp)   (iNetTransport/storage: /www/log/YYYYMMDD.csv, old days removed)
  -> HttpLittleFsFiles    (an iLogStore: appends wait while a file is downloaded)
hts221, lps35hw           (isensor, on Stm32HalI2CTransport: I2C2, interrupts)
xHttpClient + HttpDate    (clock.cpp: GET TIME_URL, its Date header sets the RTC)

WebHmi (web.cpp)          xHttpServer: / -> /hmi.html#live, /api/tags, /logs, /api/logs, the pages
  -> HttpLittleFsFiles    (iNetTransport/storage: /www on LittleFS), then the firmware's copy
  -> idisplay::xTagTable  (iDisplay/hmi: the values below), writeTagsJson()

LittleFsNor               (iNetTransport/storage: LittleFS with static buffers)
  -> QspiNorFlash         (iNetTransport/storage: the chip's commands, an iNorFlash)
  -> Stm32QspiBus         (iNetTransport/hw/stm32: ST's HAL QSPI, interrupt-driven)

xWifi                     (iNetTransport/hw/freertos: sockets, xClient, the driver thread)
  -> eswifi::Ism43362     (iNetTransport/ism43362: the module's AT commands, non-blocking)
  -> Stm32EsWifiSpiBus    (iNetTransport/hw/stm32: SPI3 16-bit words, CS, RSTN, WAKEUP, READY)
```

Status: built here (xPack GCC 14, ST's L4 HAL, FreeRTOS 10.3.1 and 10.6.2),
**not run on the board yet**. The driver and the bus are tested on the PC
against a simulated module (`Ism43362_test`, `Stm32EsWifiSpiBus_test`), and
ST's own es_wifi.c runs against the same simulation (`Ism43362Ref_test`).
The flash's driver runs on the PC against a simulated MX25R6435F
(`QspiNorFlash_test`), and with `Stm32QspiBus` on ST's real HAL QSPI driver
over a simulated QUADSPI peripheral (`QspiNorFlash_hal_test`). The web HMI
(`web.cpp`, with the real generated page) runs on the PC over LittleFS on that
simulated chip and real sockets (`BringupWeb_test`), with the log's routes
and a file `CsvDayLog` wrote. The log (`CsvDayLog_test`), the Date parser
(`HttpDate_test`) and the LPS22HB on `lps35hw` (isensor's
`lps22hb_ref_test`, against ST's own driver) are tested on the PC; the
sensor thread, the RTC and the time thread only built.
Inventek's command reference wasn't read: the commands, pins and SPI framing
are from ST's es_wifi.c / es_wifi_io.c and Zephyr's eswifi driver.

## Build

Needs `arm-none-eabi-gcc` on `PATH` and ST's STM32CubeL4 package (found in
`~/STM32Cube/Repository`, or give `-DSTM32CUBE_L4_DIR=...`), which has the
HAL, CMSIS and FreeRTOS (Middlewares/Third_Party/FreeRTOS/Source).

1. The network: with LittleFS it is set at the serial terminal (`wifi
   setup`, below) and kept on the flash, so nothing needs to go into the
   build. Without LittleFS (or as the default until one is stored), copy
   `Core/Inc/wifi_secrets.h.example` to `Core/Inc/wifi_secrets.h` and put
   your network in it (git-ignored). A 2.4 GHz WPA/WPA2 network.
2. Build:

```
cmake -S . -B build -G "Unix Makefiles" -DLITTLEFS_DIR=<littlefs v2.9.3>
cmake --build build
```

LittleFS: when `-DLITTLEFS_DIR` isn't given, a `littlefs` clone next to the
repository's folder is used if there is one (`git clone --branch v2.9.3
https://github.com/littlefs-project/littlefs` from the folder that holds the
repository); `-DLITTLEFS_DIR=OFF` builds without it.

**In STM32CubeIDE** (it brings the compiler, make and CMake): File > Import >
Existing Projects into Workspace, this folder (`b_l475e_iot01a_bringup`),
then Project > Build Project. It is a CubeIDE CMake project, like the L432
bring-up's: `Debug/b_l475e_iot01a_bringup.elf` (and `.bin`, `.hex`, `.map`).
Debug and Release are both built at -Os. Options go into the project's CMake
settings (C/C++ Build), for example `-DSTM32CUBE_L4_DIR=<folder>` for a package
outside `~/STM32Cube/Repository`, or `-DLITTLEFS_DIR=<folder>`; keep the
Wi-Fi passphrase out of them (the `.cproject` is committed): use
`wifi_secrets.h` or `wifi setup`. To flash and debug through the ST-LINK,
use `b_l475e_iot01a_bringup.launch` (Run > Debug Configurations, under STM32
C/C++ Application; ST-LINK GDB server, SWD, connect under reset, builds
`Debug/b_l475e_iot01a_bringup.elf` first), the L432 project's launch file with
this project's name. (Not tried here: CubeIDE wasn't run; the files
are the L432 project's, made in CubeIDE, with this project's name, MCU and
toolchain file.)

`build/b_l475e_iot01a_bringup.bin`: about 209 KB of flash, 73.0 KB of SRAM1
and all 32 KB of SRAM2. SRAM2 holds the console's storage (9.3 KB), the
largest fixed objects (12.8 KB: the Wi-Fi driver, LittleFS, the file store,
the data log, the web server, the time client, the Wi-Fi set-up) and the
rest of it, 9.9 KB, as the FreeRTOS heap's first region; the heap's second
region is 64 KB of SRAM1, so the heap is 73.9 KB in all (see "Memory"
below). Without the console (`-DTERMINAL_SHELL=OFF`) 178 KB and 68.9 KB of
SRAM1 (a heap of 60 + 19.2 KB). The web HMI's pages are about 55 KB of that
flash (the page and its gzipped copy), LittleFS 20.5 KB. Without
`-DLITTLEFS_DIR` (the flash checked, no file system, no data log, the pages
served from the firmware, no console): about 146 KB of flash, 68.5 KB of
SRAM1 (a heap of 60 + 26.1 KB). With `-DWEB_HMI=OFF` (no web server, data
log or console, three echo clients): about 76 KB of flash, 51.5 KB of SRAM1
(a heap of 44 + 26.5 KB). LittleFS: `git clone --branch
v2.9.3 https://github.com/littlefs-project/littlefs`. The web HMI needs
Python 3 at build time (iDisplay's `hmi_gen.py` makes the page). These sizes
are with a network set: without LittleFS and without `wifi_secrets.h` the Wi-Fi steps after the
module (and so the services and the web server) are dropped by the linker.

Options: `-DWIFI_SSID=... -DWIFI_PASS=...` instead of the file;
`-DWIFI_SPI_PRESCALER=SPI_BAUDRATEPRESCALER_32` for SPI3 at 2.5 MHz instead of
10 MHz; `-DWIFI_WAKE_HIGH=ON` to drive WAKEUP high (see below). The parts of
the package can be given one by one (`-DSTM32_HAL_DIR`, `-DSTM32_CMSIS_DIR`,
`-DSTM32_DEVICE_DIR`, `-DFREERTOS_DIR`, `-DCMSIS_RTOS2_INCLUDE_DIR`); a newer
`stm32_mw_freertos` (10.6.2) wants CMSIS's own `cmsis_os2.h`.

With FreeRTOS before 10.5.0 (the package's 10.3.1) services.cpp warns that a
freed client thread's stack isn't cleared (`configHEAP_CLEAR_MEMORY_ON_FREE`).

## Memory

The L475 has 96 KB of SRAM1 and 32 KB of SRAM2 (at 0x10000000). SRAM2
holds, in this order:
- `.ram2_noload`: the console's storage, built by `console.cpp` itself.
- `.ram2_bss`: variables marked `RAM2_BSS` (`Core/Inc/ram2.h`): the Wi-Fi
  driver and its bus, LittleFS, the file store, the data log, the web
  server, the time client and the Wi-Fi set-up. Zeroed at start like
  `.bss`, but not loaded.
- the rest: the FreeRTOS heap's first region.

The heap is heap_5 in two regions (`Core/Src/memory.cpp`): the rest of
SRAM2, then `configTOTAL_HEAP_SIZE - BRINGUP_HEAP_SRAM2` of SRAM1
(`FreeRTOSConfig.h`; `BRINGUP_HEAP_SRAM2` is 8 KB, and the link fails if
SRAM2 has less left). `.preinit_array` zeroes `.ram2_bss` and defines the
regions after the startup code has zeroed `.bss` and before any constructor
runs. One allocation never spans both regions, so the largest block is
SRAM1's part (64 KB with the console). The stats line's heap figures, and
the `heap` tag, cover both regions. The linker's SRAM2 line always reads
100%, because the heap region takes the rest of it.

Nothing in SRAM2 is a DMA buffer: SPI3, QUADSPI, I2C2 and USART1 all run on
interrupts. Whether the L4's DMA can reach SRAM2 at 0x10000000 wasn't
checked (RM0351 not read here). Don't put a buffer used by DMA in SRAM2.

## Run

1. Plug the ST-LINK USB (CN7) into the PC and drag the `.bin` onto the
   `DIS_L4IOT` drive.
2. Open the ST-LINK's virtual COM port at 115200 8N1 and press reset. What
   to expect (the steps, not real numbers):

```
[    0.010] === iNetTransport bring-up: B-L475E-IOT01A QSPI flash + Wi-Fi (ISM43362) ===
[    0.010] SYSCLK 80 MHz, LSE running (MSI trimmed), reset cause: reset pin
[    0.0..] [flash] JEDEC ID C22817, 8192 KB, quad I/O, high performance, 40 MHz, 1 status write(s), ready in ... ms
[    ....] [flash] LittleFS mounted in ... ms (... erases, ... programs: a first start formats): ... of 2048 blocks of 4096 B in use
[    ....] [flash] boot.cnt: start number 1
[    ....] [time] RTC on the LSE, not set: the time comes from http://www.google.com/generate_204 once the network is up
[    ....] [log] a record every 60 s into /www/log (a CSV file a day, UTC+0 s), 10 records an append
[    ....] [sensors] HTS221: 22.4 C, 41.0 %RH
[    ....] [sensors] LPS22HB: 1013.27 hPa, 23.1 C
[    0.011] [wifi] ISM43362 on SPI3 at 10000 kHz, 16-bit words: CS PE0, RSTN PE8, WAKEUP PB13 low, READY PE1
[    0.6..] [wifi] module ready in ... ms: firmware (I?'s field), MAC ..:..:..:..:..:..
[    ....] [wifi] joining "your-network"...
[    ....] [wifi] joined in ... ms, RSSI -50 dBm
[    ....] [wifi] address 192.168.1.23/24, gateway 192.168.1.1, dns 192.168.1.1 (the module's DHCP)
[    ....] [wifi] DNS: pool.ntp.org is ...
[    ....] [wifi] services: echo :7, 1 clients at once
[    ....] [web] /www/hmi.html: written to the flash (37703 B, ... ms)        (later starts: "on the flash already")
[    ....] [web] /www/hmi.html.gz: written to the flash (12031 B, ... ms)
[    ....] [web] HMI on http://192.168.1.23/ (-> /hmi.html#live), 2 clients at once; pages: 0 on the flash already, 2 written, 0 from the firmware
[    ....] [web] the data log: http://192.168.1.23/logs
[    ....] [time] RTC set from http://www.google.com/generate_204: Mon, 07 Dec 2026 12:34:56 GMT (... ms)
[   10.0.] [stats] up 10 s, heap free ... (lowest ...), this thread's stack ... B never used
[   10.0.] [stats] flash: ... operations, 0 failed, 0 aborted, 0 HAL errors, 0 re-inits
[   10.0.] [stats] time: Mon, 07 Dec 2026 12:35:02 GMT, 1 syncs, 0 failed, last moved 0 s
[   10.0.] [stats] sensors: HTS221 ok 22.4 C 41.0 %RH (9 readings), LPS22HB ok 1013.27 hPa 23.1 C (9)
[   10.0.] [stats] log: 0 records written, 0 waiting, 0 dropped, 0 appends (0 busy, 0 failed, 0 full), 0 files removed, 0 KB free, last (none yet)
[   10.0.] [stats] web: ... connections, ... requests, 0 answered with errors, ... timeouts, 0 refused (no thread), 0 now
```

The first start formats the chip's file system (LittleFS erases only what
it uses, so this is quick); after that the status write count is 0 (QE and
the high-performance bit are kept in the chip) and the start number goes up
by one each reset. The flash's log lines come before the Wi-Fi's, so a board
without a network still shows them.

3. From the PC, on the same network:

```
python3 iNetTransport/tools/net_bringup.py 192.168.1.23 --wifi --clients 1
```

and open `http://192.168.1.23/` in a browser: it goes on to the HMI page in
Live mode, a 128x64 panel drawn as iDisplay draws it, six screens (board,
Wi-Fi, flash, web, sensors, data log) moved through with the page's keys, the values read every
second. The page's Samples mode shows the JSON's made-up values instead. Edits
on the page never reach the board (the preview never writes).

When a step fails the log says what to look at. READY (PE1) never rising
means the module isn't running; READY rising but nothing answered points at
SPI3 or its speed.

`http://192.168.1.23/logs` lists the log's files, newest first, each a link
to download (`/log/20261207.csv`); `/api/logs` is the same as JSON.

## The console: logins and Wi-Fi set-up on the serial port

With LittleFS and the web HMI (`-DTERMINAL_SHELL=ON`, the default), the
ST-LINK's virtual COM port is also a terminal: iDisplay's `xShell` on USART1
(115200 8N1, interrupt-driven), with iAuth's logins. Use PuTTY (or any
VT100 terminal) set to UTF-8.

- **The first admin**: a new board (no `/etc/users` on the flash) asks at the
  terminal for a name and a password, twice. There is no password in the
  firmware; being at the cable is the proof. A `/etc/users` that is there
  but can't be read refuses every login (it is never taken as "no users").
- **Passwords** are PBKDF2-SHA-256 hashes with a salt from the L475's RNG,
  in `/etc/users` (iAuth's blob, saved whole: a new file then a rename, so a
  power cut leaves the old table or the new one). Typed passwords are echoed
  as stars and wiped once used. `help` lists what the role may do: `user
  add/del/list/passwd`, `passwd`, `logout`, `tags`, `get`, `set`, `log [n]`.
- **Wi-Fi** (admins): `wifi` (status), `wifi scan`, `wifi join <n>` (from
  the scan) or `wifi join` (an SSID typed), `wifi forget`, and `wifi setup`,
  a screen: the networks found, strongest first, picked with Up/Down and
  Enter, `t` to type an SSID, `r` to scan again, `f` to forget, Esc back to
  the prompt. The network is saved in `/etc/wifi` and joined at once, and at
  every start from then on (the compiled `WIFI_SSID` only while nothing is
  stored). **The Wi-Fi passphrase is stored in the clear** in `/etc/wifi`:
  the module needs it to join, so it can't be hashed. Anyone who can read
  the QSPI flash (a probe on the chip, or the board's SWD) can read it.
- **The log**: once the shell runs, the log lines no longer go to the port
  (they would garble a typed password's line): they go to a ring of the
  last 32, read with `log [n]`. Lines before that, and panics, still go
  straight out.
- The services and the web server start once the link first has an
  address, so a board set up at the terminal brings them up when it joins.
- RAM: the console's storage (about 9.3 KB: the shell, the user table, the
  log ring) is in SRAM2, which nothing else uses; its two threads (3 KB and
  2.5 KB) come from the heap.

## The time, the sensors and the data log

- **The time** (`clock.cpp`): the RTC on the LSE (32.768 kHz; the LSI's
  32 kHz, about 1 % off, if the crystal didn't start), kept through a reset.
  The ISM43362 has no SNTP command, so a thread GETs `TIME_URL` (default
  Google's `generate_204`, plain HTTP, no body) with `xHttpClient` and takes
  the answer's `Date` header (RFC 9110: a server with a clock sends one;
  `httpdate::parse()` reads all three of HTTP's date forms). At once, then
  every 6 hours (`TIME_SYNC_MS`; every minute until the first). Good to about
  a second; a date before 2026 is refused. Nothing proves the answer genuine
  (plain HTTP): fine for dating records, not for security. Any server with a
  clock will do: `-DTIME_URL="\"http://192.168.1.10/\""` for one on the LAN.
  RTC backup register 0 holds a mark that the time was set from a server, so
  an RTC still at its reset date isn't taken for the time.
- **The sensors** (`sensors.cpp`): the HTS221 (0x5F) and LPS22HB (0x5D) on
  I2C2 (PB10/PB11), through isensor's `hts221` and `lps35hw` (the LPS22HB has
  the LPS35HW's registers) on `Stm32HalI2CTransport`, one thread running both
  state machines. A reading over 5 s old counts as none (NAN, an empty CSV
  field). Both sit on the board beside the MCU and the module: they read the
  board's air, a degree or more warm.
- **The data log** (`datalog.cpp`, with LittleFS and the web HMI): every
  minute (`LOG_PERIOD_MS`) a record, written 10 at a time
  (`LOG_FLUSH_RECORDS`; or after 10 min) so the flash sees few writes and a
  power cut loses at most those. Files in `/www/log`:

  ```
  20261207.csv    utc,boot,uptime_s,t_c,rh_pct,p_hpa,lps_t_c,heap,rssi
                  2026-12-07T12:34:00Z,42,3600,22.41,41.0,1013.27,23.12,21344,-52
  b00042.csv      the records of start 42 made before the time was known (utc empty)
  ```

  A day is UTC (`-DLOG_DAY_OFFSET_S=-21600` for a fixed offset; no daylight
  saving). An append is all or nothing (LittleFS commits a file only when its
  write succeeded). While a file is being downloaded its append waits and is
  tried every 5 s; up to 32 records wait in RAM, then the newest are dropped
  and counted. When less than 512 KB is free (`LOG_MIN_FREE_KB`; checked
  hourly, LittleFS's count walks the file system) the oldest files go: other
  starts' undated files first, then the oldest days; never the file being
  written. At 9 columns a record is about 70 bytes, 100 KB a day: the 8 MB
  chip holds about 80 days.
- Sizes: the three add about 35 KB of flash (LittleFS's appends, the HTTP
  client, the HAL's I2C and RTC drivers) and 11 KB of RAM (the log's buffers,
  the two threads' stacks in the heap, now 68 KB).
- The AWS build has the time and the sensors (on its stats line), no data log
  (no web HMI to download it from).

## The AWS build: AWS IoT Core over MQTT and mutual TLS

With `-DMBEDTLS_DIR=<mbedTLS 3.6 source>` CMake also builds
`b_l475e_iot01a_aws.bin`: the same steps up to DNS, then, instead of the echo
service, an MQTT connection to AWS IoT Core on port 8883 with the thing's
certificate:

```
xMqttClient    (iNetTransport/hw/freertos: the session, reconnects, QoS 1)
  -> MbedTlsClient (iNetTransport/tls: mbedTLS 3.6 on the L475, TLS 1.2)
  -> xClient on xWifi -> eswifi::Ism43362 (a plain TCP socket on the module)
```

It publishes `{"seq":..,"uptime_s":..,"rssi_dbm":..,"heap_free":..,"heap_lowest":..}`
to `dt/<thing>/status` every 30 s (QoS 1), and logs what arrives on
`cmd/<thing>/#`. Entropy comes from the L475's RNG (clocked from the PLL's Q
output, 40 MHz). X-CUBE-AWS (v3.0.0, in cgriffis46/Claude-AWS-Interface) wasn't
used: it is for the B-U585I-IOT02A only (TF-M, the MXCHIP module); the L475
was v1.x's board. Our own MQTT client and mbedTLS do the job here.

### In the AWS IoT console

1. **Things -> Create thing**, a name (e.g. `b-l475e-iot01a-1`): it is also
   the MQTT client id.
2. **A certificate**: "Auto-generate" gives an RSA 2048 key and its
   certificate (download both: the key can't be downloaded later), or sign a
   CSR for an EC P-256 key made on your PC
   (`openssl ecparam -name prime256v1 -genkey -noout | openssl pkcs8 -topk8 -nocrypt`).
   Activate it.
3. **A policy** on the certificate. At least (the form is general knowledge
   of AWS IoT policies; `REGION`, `ACCOUNT`, `THING` yours):

```json
{
  "Version": "2012-10-17",
  "Statement": [
    { "Effect": "Allow", "Action": "iot:Connect",
      "Resource": "arn:aws:iot:REGION:ACCOUNT:client/${iot:Connection.Thing.ThingName}" },
    { "Effect": "Allow", "Action": "iot:Publish",
      "Resource": "arn:aws:iot:REGION:ACCOUNT:topic/dt/THING/*" },
    { "Effect": "Allow", "Action": "iot:Subscribe",
      "Resource": "arn:aws:iot:REGION:ACCOUNT:topicfilter/cmd/THING/*" },
    { "Effect": "Allow", "Action": "iot:Receive",
      "Resource": "arn:aws:iot:REGION:ACCOUNT:topic/cmd/THING/*" }
  ]
}
```

4. **Settings -> Device data endpoint**: `xxxx-ats.iot.<region>.amazonaws.com`.

### Build and run

1. Copy `Core/Inc/aws_secrets.h.example` to `Core/Inc/aws_secrets.h`
   (git-ignored) and put in the endpoint, the thing's name, its certificate and
   its key (each PEM line a C string ending in `\n`). The Wi-Fi network as
   above. The key ends up in the `.bin` in the clear: keep the file to
   yourself, and revoke the certificate if the board is lost.
2. Build:

```
cmake -S . -B build -G "Unix Makefiles" -DMBEDTLS_DIR=<mbedtls-3.6.2>
cmake --build build
```

`build/b_l475e_iot01a_aws.bin`: 83.9 KB of SRAM1 and all of SRAM2 (a heap of
72 KB in SRAM1, where a TLS connection's buffers fit, and 24.8 KB in SRAM2),
measured with a throwaway certificate and key.
The AWS build has no console: with LittleFS it joins the network stored in
`/etc/wifi` (set with the bring-up build's `wifi setup`; the file system is
the same), else `WIFI_SSID`.

3. Flash it as above. After the DNS line the log says:

```
[aws] certificates and key parsed (... ms), heap free ...
[aws] connecting to xxxx-ats.iot.us-east-1.amazonaws.com:8883 as "b-l475e-iot01a-1"; publishing dt/b-l475e-iot01a-1/status every 30 s, listening on cmd/b-l475e-iot01a-1/#
[aws] connected to ... (... ms since start, connection 1, ALPN none), heap free ... (lowest ...)
[aws] published dt/b-l475e-iot01a-1/status: {"seq":1,...} (... ms)
[stats] aws: connected, connects 1, drops 0, TLS failures 0 (handshakes 1), published 1, received 0, mqtt stack free ... B
```

4. In the console's **MQTT test client**, subscribe to `dt/#` to see the
   status, and publish to `cmd/<thing>/hello`: the board logs it.

When the handshake fails, the log says why. "Doesn't chain to aws_root_ca.h"
or "isn't for <endpoint>" points at the endpoint; "AWS refused us" at the
thing's certificate (registered? active?). A connection that is made and
dropped at once is usually the policy (the client id must be the thing's
name).

### What the AWS build doesn't know

- **Not run against AWS**, nor on the board. On the PC: MbedTlsClient against
  OpenSSL's s_server with an AWS-shaped chain (an RSA root, an intermediate,
  an RSA server certificate; EC and RSA client keys; ALPN), and xMqttClient
  over TLS through the simulated W5500 to an mbedTLS server in front of a
  simulated broker (`MbedTlsClient_test`, `xMqttTls_test`).
- **No clock**: the certificates' dates aren't checked (mbedTLS without
  `MBEDTLS_HAVE_TIME_DATE`). The chain, the signatures and the name are.
- **Heap**: a connection took at most 31 KB of mbedTLS heap on a 64-bit PC
  (less on the M4), plus 4 KB for the parsed certificates and key. That the
  76 KB heap is enough on the board (with the module's socket buffers, the
  threads and the MQTT buffers) is an estimate: the log shows the lowest
  free heap. A TLS allocation that doesn't fit fails the handshake (retried
  later) rather than stopping the board.
- **Stack**: the handshake runs on the MQTT thread (6 KB). mbedTLS's largest
  frames are about 1.1 KB (GCC's `-fstack-usage`); the call chains weren't
  added up. The stats line shows what is left.
- **Time to connect**: an RSA 2048 signature, RSA checks of the chain and an
  ECDHE on an 80 MHz M4 take a few seconds at a guess; the handshake allows
  15 s for each of the endpoint's answers.
- The Amazon root certificates (`Core/Inc/aws_root_ca.h`) come from Ubuntu's
  ca-certificates, not from amazontrust.com (unreachable here): compare their
  fingerprints with AWS's.
- No Device Shadow, Jobs or OTA, no fleet provisioning, no key in secure
  storage (it's in flash, in the image).

## The web HMI

- The panel is `hmi/bringup.json` (an SSD1306 128x64 layout: the same JSON
  would drive a real panel through `xHmi`). CMake runs iDisplay's
  `hmi_gen.py` on it and `tools/embed_pages.py` turns the preview page (and a
  gzipped copy) into `web_pages.cpp`, so the firmware carries the page.
- At each start `web_install_pages()` compares the pages on the flash
  (`/www/hmi.html`, `/www/hmi.html.gz`) with the firmware's and writes only
  those that differ (whole, the old file replaced in one step, read back):
  a new firmware brings its page along, a same one writes nothing. If one
  can't be written, the firmware's pages are served for that run.
- The server: `GET /` is a 302 to `/hmi.html#live`; `GET /api/tags?names=`
  answers from an `xTagTable` of values the bring-up thread copies every half
  second (32 bits each, so a client thread reads them whole); anything else
  comes from the flash, then from the firmware's copy (gzipped to a browser
  that takes it). Two connections at once (`-DWEB_CLIENTS`), each with a 4 KB
  thread from the heap while connected; one echo client is left
  (`-DWIFI_ECHO_CLIENTS`): the module has four sockets.
- Plain HTTP and read only: nothing is written through it and no login is
  asked for. Uploading pages (`HttpFileAdmin`) needs `WebAuth`, which wants
  HTTPS: not in this firmware (mbedTLS's server would take about 30 KB of
  heap a connection).
- The AWS build has no web HMI.

## What isn't known

**On the board** (the owner's, 2026-12-08, the first run): the clock (80 MHz,
LSE running), the QSPI flash (the MX25R6435F, ID C22817, quad I/O, high
performance at 40 MHz, one status write), LittleFS (formatted on that first
start and mounted in 93 ms), the console (no users: the first admin made at
the terminal, logins), both sensors (HTS221 27.5 C 29.4 %RH, LPS22HB 1007.45
hPa) and the memory layout (heap_5 in both regions: 50.7 KB free before the
network starts) all worked. The Wi-Fi didn't: a scan answered without error
and found no networks, and about one module command in twenty is answered
ERROR (which ones wasn't seen). The firmware now logs every ERROR with its
command and each line of a scan's answers (`[wifi] scan ...`, `[wifi] ERROR
...`; `eswifi::Param::answerTap`), and with the console the stats lines come
every minute (`STATS_PERIOD_MS`), so `log` still holds them. Joining by a
typed SSID worked (RSSI about -50, the time set from the Date header), but the
address shown was DNS1's (1.1.1.1), read from the wrong field of `C?`'s answer;
fixed in the driver, and then shown right (192.168.4.156). The scan's lines
come as `[SOMA]#001,...[EOMA]`, each answer after the first starting with a
line feed and "\r\n" before its network, which the driver skipped; it now
reads every line of an answer: `wifi scan` then listed 13 networks on the
board, strongest first. The web HMI page was served
and shown in a browser. Four module resets and four
timeouts in the first ten minutes aren't explained yet.

- **The memory layout on the board**: built and linked, never run. Whether
  `.preinit_array` runs before the first allocation (newlib's
  `__libc_init_array` is meant to run it first; read in the startup file,
  not in newlib), and the heap's lowest point with both regions in use,
  aren't known yet. The stats line reports the lowest point. A heap fault
  at start points here first.

- **The console on the board**: never run there, nor in PuTTY with this
  firmware (the shell's logins and Wi-Fi screen run on the PC against a
  VT100 model: iDisplay's `shell_auth_test`). How long a login's PBKDF2
  takes on the M4 (estimated at about 1.6 s for 20000 iterations), whether
  the arrow keys reach the screen, and the console thread's stack use are
  unknown. The scan's answer from a real module is inferred from ST's code.
  No factory reset yet (erasing `/etc/users`).

- **The time, the sensors and the data log on the board**: never run there.
  Whether `TIME_URL` answers through the module (and how its Date is),
  whether the LSE starts, the sensors' addresses (0x5F, 0x5D: ST's BSP), how
  long an append and the hourly free-space walk hold LittleFS's lock (the
  web server waits on it meanwhile), and the bring-up thread's stack use with
  the log (3 KB; the stats line says what's left) are unknown.
- A browser setting the time was considered and left out: it would be an
  unauthenticated write over plain HTTP.

- **The web HMI on the board**: never run there. How fast the module serves
  a 12 KB page (each R0/S3 is a command), whether a browser's second
  connection waits for a free socket gracefully, and the heap's low point
  with two clients are unknown; the stats line logs the heap's lowest.

- **The QSPI flash on the board**: never run there. The chip's commands,
  register bits, timings and the peripheral's settings are ST's (the BSP's
  `stm32l475e_iot01_qspi.c` and `mx25r6435f.h`); Macronix's datasheet
  wasn't read. The simulated QUADSPI's register behaviour (when a command
  starts, the L475's extra bytes after a read) is general knowledge of
  RM0351 and ST's errata workaround in the HAL, not checked against them.
- **Formatting**: a chip that holds anything but LittleFS (ST's demos write
  to it) is formatted at the first start: everything on it is lost.
- The flash's waits sleep a tick each (`osDelay(1)`), not woken by the QSPI
  interrupt, so a short command costs about a millisecond.

- **WAKEUP (PB13)**: ST's es_wifi_io.c drives it low, Zephyr's devicetree
  calls it active high and drives it high. Low by default; if the module
  never answers, try `-DWIFI_WAKE_HIGH=ON`.
- **SPI speed**: ST runs 10 MHz ("up to 20"), Zephyr 2 MHz.
- **Reading**: a word at a time while READY stays high, 0x0000 sent (Zephyr
  sends nothing, ST its buffer's old bytes); how fast READY falls after the
  last word, and whether MOSI matters while reading, weren't checked.
- **Time**: the module gives none (no SNTP command was found): it comes from
  an HTTP Date header instead (above).
- The other SPI3 devices: the SPIRIT1 (SPSGRF) is shut down (SDN high) and
  the SPBTLE-RF held in reset, both deselected, so neither drives MISO.
  Sharing SPI3 with them (the simulated ISS merged in) needs a bus mutex and
  the data size switched per transfer, not written yet.
- The board's schematic wasn't read: the pins are ST's example's and BSP's.
