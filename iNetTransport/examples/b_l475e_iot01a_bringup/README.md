# b_l475e_iot01a_bringup: the B-L475E-IOT01A's QSPI flash, Wi-Fi (and AWS IoT)

First the board's QSPI flash (a Macronix MX25R6435F, 8 MB, on QUADSPI): the
chip's JEDEC ID, quad mode, high-performance mode at 40 MHz, then LittleFS
on the whole chip (with `-DLITTLEFS_DIR`) and a boot counter in `boot.cnt`.
Then it brings up the board's Wi-Fi module (an Inventek ISM43362, eS-WiFi, on SPI3)
on FreeRTOS, one step at a time, and says on the log what each step found:
the module (reset, prompt, firmware, MAC), joining the network, the address
the module's own DHCP got, a DNS lookup, then the echo service on port 7 for
`iNetTransport/tools/net_bringup.py`.

```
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
over a simulated QUADSPI peripheral (`QspiNorFlash_hal_test`).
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
cmake -S . -B build -G "Unix Makefiles" -DLITTLEFS_DIR=<littlefs v2.9.3>
cmake --build build
```

`build/b_l475e_iot01a_bringup.bin`: about 65 KB of flash, 60.3 KB of RAM
(48 KB of it the FreeRTOS heap); LittleFS is 20.5 KB of that flash. Without
`-DLITTLEFS_DIR` (the flash checked, no file system): about 44 KB of flash,
59.1 KB of RAM. LittleFS: `git clone --branch v2.9.3
https://github.com/littlefs-project/littlefs`.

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
[    0.010] === iNetTransport bring-up: B-L475E-IOT01A QSPI flash + Wi-Fi (ISM43362) ===
[    0.010] SYSCLK 80 MHz, LSE running (MSI trimmed), reset cause: reset pin
[    0.0..] [flash] JEDEC ID C22817, 8192 KB, quad I/O, high performance, 40 MHz, 1 status write(s), ready in ... ms
[    ....] [flash] LittleFS mounted in ... ms (... erases, ... programs: a first start formats): ... of 2048 blocks of 4096 B in use
[    ....] [flash] boot.cnt: start number 1
[    0.011] [wifi] ISM43362 on SPI3 at 10000 kHz, 16-bit words: CS PE0, RSTN PE8, WAKEUP PB13 low, READY PE1
[    0.6..] [wifi] module ready in ... ms: firmware (I?'s field), MAC ..:..:..:..:..:..
[    ....] [wifi] joining "your-network"...
[    ....] [wifi] joined in ... ms, RSSI -50 dBm
[    ....] [wifi] address 192.168.1.23/24, gateway 192.168.1.1, dns 192.168.1.1 (the module's DHCP)
[    ....] [wifi] DNS: pool.ntp.org is ...
[    ....] [wifi] services: echo :7, 3 clients at once
[   10.0.] [stats] up 10 s, heap free ... (lowest ...)
[   10.0.] [stats] flash: ... operations, 0 failed, 0 aborted, 0 HAL errors, 0 re-inits
```

The first start formats the chip's file system (LittleFS erases only what
it uses, so this is quick); after that the status write count is 0 (QE and
the high-performance bit are kept in the chip) and the start number goes up
by one each reset. The flash's log lines come before the Wi-Fi's, so a board
without a network still shows them.

3. From the PC, on the same network:

```
python3 iNetTransport/tools/net_bringup.py 192.168.1.23 --wifi --clients 3
```

When a step fails the log says what to look at. READY (PE1) never rising
means the module isn't running; READY rising but nothing answered points at
SPI3 or its speed.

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

`build/b_l475e_iot01a_aws.bin`: about 138 KB of flash, 90.9 KB of RAM (76 KB
of it the FreeRTOS heap), measured with a throwaway certificate and key.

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

## What isn't known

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
- **Time**: the module gives none (no SNTP command was found), so there is
  no time on the log.
- The other SPI3 devices: the SPIRIT1 (SPSGRF) is shut down (SDN high) and
  the SPBTLE-RF held in reset, both deselected, so neither drives MISO.
  Sharing SPI3 with them (the simulated ISS merged in) needs a bus mutex and
  the data size switched per transfer, not written yet.
- The board's schematic wasn't read: the pins are ST's example's and BSP's.
