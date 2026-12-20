# iVision: the vision node

A Raspberry Pi with a camera, later with a Hailo accelerator. Phase 0
reads 1D barcodes and QR codes, and sends each read to AWS IoT Core over
MQTT with mutual TLS. The PLC (or anything else subscribed in AWS) takes
it from there. There is no Modbus and no PLC link on the node itself.

**Advisory only.** Nothing here may be part of a safety function. A
missed read is reported as a NoRead in triggered mode; continuous mode
has no notion of a code that should have been there.

## The parts

```
camera thread ──> FrameSlot ──> main loop ──────────────> MqttBarcodeSink ──> pump thread
 (libcamera or    one frame,     BarcodeNode:               an outbox            │
  still images)   newest wins    ZXingDecoder, filter,      (lost: counted)      v
                                 triggers                              xMqttClient (its thread)
                                                                       MbedTlsClient, SocketNetDevice
                                                                                 │
                                                                                 v
                                                                          AWS IoT Core
```

- `vision_core` (`inc/`, `src/`; C++14, Linux):
  - `VisionTypes`: `GrayImage`, `BarcodeFormat`, format sets, `BarcodeRead`.
  - `FrameSlot`: the camera-to-decoder hand-over, one frame deep. The
    newest frame wins and a frame the decoder never saw is counted.
  - `BarcodeFilter`: continuous mode's memory of the codes in view. A code
    is new again once it has been out of view for `goneMs`.
  - `BarcodeNode`: the state machine, polled (`onFrame()`, `main()`,
    `trigger()`). It has two modes:
    - Continuous: every new code, once.
    - Triggered: a window of `windowMs` after each trigger. Frames exposed
      before the trigger are skipped. The window closes at `codesPerTrigger`
      different codes, or with a NoRead. A trigger during an open window
      closes the old one first. With `codesPerTrigger` 1, each trigger gets
      exactly one event (checked over 20000 random steps).
  - `BarcodeJson`: the messages.
  - `MqttBarcodeSink`: the outbox and its pump.
  - `PnmImage`, `PnmFileCamera`: still images for the bench and the tests.
- `vision_zxing`: `ZXingDecoder` on ZXing-C++ v2.3.0, built from source
  with readers only.
- `vision_libcamera`: `LibcameraCamera` (`hw/linux`), which takes the Y
  plane of YUV420 or NV12. Built as C++20 because libcamera's headers need
  it from 0.6 on. It builds against libcamera 0.2 (Ubuntu's) and 0.8
  (Raspberry Pi's fork).
- `barcode_node` (`apps/barcode_node`): the program. It uses
  iNetTransport's `xMqttClient`, `MbedTlsClient` and `SocketNetDevice`,
  running on itransport's `linux_rtos` (FreeRTOS's calls on pthreads), so it
  is the same MQTT and TLS code the STM32 boards run.

## Messages

`dt/<thing>/barcode` (QoS 1), one message for each read or no-read:

```json
{"v":1,"node":"line1-bc","boot":3735928559,"seq":42,"event":"read","trigger":7,
 "format":"EAN-13","text":"4006381333931","utc":"2026-12-17T11:54:56.789Z",
 "frame":1234,"frames":3,"decode_us":8120}
```

The fields:
- `boot`: random at each start.
- `seq`: counts from 1 within a boot.
- `trigger`: present in triggered mode only.
- `utc`: when the frame was exposed. It is absent until the Pi's clock has
  been set (before 2025 counts as not set).
- `frames`: how many frames the window took.
- `format`: ZXing's name for the format (EAN-13, UPC-A, Code128, QRCode...).

**The receiver must drop repeats by (node, boot, seq):** QoS 1 delivers
at least once.

How the text is encoded:
- `text` is the human-readable form, GS1 parentheses included.
- Control characters are escaped.
- Text that isn't valid UTF-8 has U+FFFD in place of the bad bytes, and the
  raw bytes are also sent as `"hex"`.
- A code longer than 512 bytes is cut and marked `"truncated":true`.

A no-read is `"event":"noread"`, without format or text.

A read a script accepted with a label (below) carries `"label":"gtin"`.

`dt/<thing>/status` (QoS 0) is sent every `--status-s` seconds. It carries
`state` ("online"), uptime, mode, camera ("ok", "stale", "errors" or
"failed"), frames, frames dropped by the slot, reads, no-reads, triggers,
overlapping triggers, the longest decode, the outbox, and messages lost.
With `--script` it also carries `script` ("running", "ended" or "failed"),
`script_accepted` and `script_dropped` (reads the queue had no room for, or
that came while no program ran).

"offline" comes in two ways:
- As the MQTT will (QoS 1), when the node vanishes.
- Sent by the node as it stops (QoS 1, waited for), after its last read.

"offline" carries only `v`, `node`, `boot` and `state`.

While the broker can't be reached, events wait in the outbox (`--outbox`,
256). When it is full, the newest event is dropped and counted as `lost`.

## Choosing codes with a script (`--script`)

A customer's MicroPython program decides which reads go on: each read goes
to it (`barcode.next()`), and only what it accepts (`barcode.accept(code,
label)`) is sent, numbered again from 1 with no gaps. Regular expressions
are MicroPython's `re` with `{m,n}` added (iMicroPython's README has what it
does and doesn't take, and the `barcode` module):

```python
import barcode, re

gtin = re.compile(r"^\d{12,14}$")            # UPC-A, EAN-13, ITF-14
lot = re.compile(r"^(?:BOX|PALLET)-\d{1,4}")

while True:
    code = barcode.next()
    if gtin.match(code.text):
        barcode.accept(code, "gtin")
    elif lot.match(code.text):
        barcode.accept(code, "lot")
```

```bash
pip install mpy-cross==1.24.1.post3
mpy-cross gtin_lot.py
./barcode_node ... --script gtin_lot.mpy [--script-heap 1024] [--regex-steps 100000] [--script-queue 16]
```

- The program runs in its own thread with a 1 MB heap (`--script-heap`, KB)
  and a step budget a match (`--regex-steps`): a pattern that backtracks
  without end raises `RuntimeError` in the script instead of hanging it.
- Reads wait for it in a queue (`--script-queue`, 16). When it's full the
  newest read is dropped and counted (`script_dropped`).
- A program that fails or returns is logged with its traceback, and from
  then on **reads are dropped, never sent unfiltered**, until the node
  restarts. The status says "failed" or "ended".
- No-reads (triggered mode) go on as before, without the script. In
  triggered mode a trigger whose codes the script all passes over sends
  nothing: no no-read either.
- `print()` in the program goes to the node's log as `script: ...`.
- Only `.mpy` files from mpy-cross 1.24.1 are taken.

## Running it on a Pi

Build (Raspberry Pi OS Bookworm; `libcamera-dev` from Raspberry Pi's
repository):

```bash
sudo apt install cmake g++ libcamera-dev pkg-config
```

```bash
git clone --branch v2.3.0 https://github.com/zxing-cpp/zxing-cpp
```

```bash
git clone --branch v3.6.2 https://github.com/Mbed-TLS/mbedtls && (cd mbedtls && git submodule update --init)
```

```bash
cmake -S iVision -B build -DZXING_DIR=$PWD/zxing-cpp -DMBEDTLS_DIR=$PWD/mbedtls && cmake --build build -j4
```

AWS IoT Core: the console steps below are general knowledge of AWS's
console, not tried from here.

1. IoT Core → Manage → Things → Create a thing (`line1-bc`), auto-generate
   a certificate, and download it, its private key and Amazon Root CA 1.
2. Attach a policy (account and region filled in):

   ```json
   {"Version": "2012-10-17", "Statement": [
     {"Effect": "Allow", "Action": "iot:Connect",
      "Resource": "arn:aws:iot:REGION:ACCOUNT:client/${iot:Connection.Thing.ThingName}"},
     {"Effect": "Allow", "Action": "iot:Publish",
      "Resource": ["arn:aws:iot:REGION:ACCOUNT:topic/dt/${iot:Connection.Thing.ThingName}/barcode",
                   "arn:aws:iot:REGION:ACCOUNT:topic/dt/${iot:Connection.Thing.ThingName}/status"]}]}
   ```

   The node subscribes to nothing.
3. The endpoint is under Settings: `xxxxxxxx-ats.iot.REGION.amazonaws.com`.

Then:

```bash
chmod 600 line1-bc.private.pem.key
```

```bash
./build/barcode_node --mqtt-host xxxxxxxx-ats.iot.REGION.amazonaws.com --thing line1-bc --ca AmazonRootCA1.pem --cert line1-bc.cert.pem --key line1-bc.private.pem.key --exposure-us 300
```

Options worth knowing:
- `--mode triggered --trigger-stdin`: a line on stdin is a trigger (a
  photoeye's GPIO comes later).
- `--images <dir>`: still images in place of the camera.
- `--no-mqtt --print`: decode only.
- `--fast`: turns off tryHarder.
- `--mqtt-port 443`: offers ALPN `x-amzn-mqtt-ca`, AWS's MQTT on 443
  (general knowledge).
- `--help`: the full list.

The Pi needs its clock set before it connects: the node's TLS checks
certificate dates (systemd's `time-sync.target`). The certificate and key
are read from files at start; nothing secret is compiled in.

## Camera sizing (general knowledge, not measured)

- A retail UPC's narrow bar is about 0.33 mm. ZXing here reads 1D codes
  from 2 pixels a bar (the decoder test), so plan for 2–3 pixels a bar.
  The Global Shutter Camera (1456 px across) then covers about 16–24 cm.
- Motion blur must stay under half a bar. At 0.5 m/s past the camera, that
  is an exposure of 330 µs or less: light the codes, set `--exposure-us`.
- 1D codes read only within about ±5–10° of square to a row or column, or
  at 90°/180°. They failed at 30–45° in the test. QR codes read at any
  angle. Mount the camera square to the conveyor.

## What the tests found

- **GS1 DataBar reads codes out of noise.** In 50 empty frames ZXing
  reported 112–118 DataBar codes with tryHarder on, and 1 with it off. No
  other format gave a false read. DataBar is therefore left out of `1d`;
  ask for it by name (`--formats 1d,databar`) only where it is printed.
- **ITF can be read in part.** A code turned 15° gave `0001234567` for
  `00012345678905`. ITF reads must have 14 digits and a right GS1 check
  digit (`ZXingDecoder::Config::itfLength`, `itfCheckDigit`).
- Decode time on this PC (x86-64, one core; not a Pi), tryHarder on / off:

  | Frame | tryHarder on | tryHarder off |
  | --- | --- | --- |
  | 640×480 | 6.5 ms | 1.8 ms |
  | 1456×1088 | 22 ms | 6.4 ms |
  | 1920×1080 | 29 ms | 9 ms |

  A Pi 5 is perhaps 2–3 times slower (a guess). The node takes the newest
  frame each time, so a slow decode skips frames rather than falling
  behind.
- How well reads hold up in the decoder test's sweeps:
  - 2 pixels a bar and up, for every format.
  - Motion blur up to 1.5 bars.
  - Noise up to σ 45, except ITF, which needs σ 10 or less.

## Decode bench (any frame size, and the Coral Dev Board Micro)

`decode_bench_host --images test/images [--frame 324] [--scales 150,100,50]
[--repeats 5] [--fast]` runs the test images through ZXing on a PC.
- Each image is scaled (exact area resampling, `ImageScale`) and centred in
  a square frame.
- Then a grey frame and four noise frames are decoded.
- It prints a line for each case and the totals.
- It exits 1 on a wrong or false read.

The same `DecodeBench` code runs on the Coral Dev Board Micro's Cortex-M7, so
the lines from the two can be compared. See
`examples/coralmicro/decode_bench/README.md`: there, the board's 324x324
camera is checked first, with no network.

At 324x324 on the PC there were 43 cases: 30 read, 8 missed, 0 wrong and 0
false reads. Each decode took 1.3-1.6 ms.
- Codes read at about 2 pixels a module.
- Below about 1.5 pixels a module, a read depends on where the bars fall on
  the pixel grid.

## Tests

```bash
cmake -S iVision -B build -DSENSOR_FW_BUILD_TESTS=ON -DZXING_DIR=<zxing-cpp> -DMBEDTLS_DIR=<mbedtls> -DLIBCAMERA_VIRTUAL_DATA=<libcamera>/share/libcamera
```

- `vision_core_test` (158 checks; the scaler, the bench, PNM images parsed
  from a buffer, labels and the script's status fields). Covered: the filter; both modes,
  including 20000 random steps of triggers and frames; the JSON, cut-off
  points, escapes and invalid UTF-8, checked against Python's json; the
  slot's threads; the outbox, with random refusals from another thread;
  the image loader and camera. ASan/UBSan and TSan clean.
- `zxing_decoder_test` (96). The images in `test/images` (made by
  `tools/make_images.py` with python-barcode and segno) decode exactly.
  Also covered: the sweeps above, empty frames, DataBar's false reads, the
  ITF guard, and the decode times. Misreads are failures.
- `libcamera_virtual_test` (19). It runs libcamera's virtual pipeline
  handler, playing the scene JPEGs at 30 fps through `LibcameraCamera`, the
  slot, the decoder and the node: all three codes, each once; a restart;
  an unknown camera. This needs a libcamera built with
  `-Dpipelines=virtual`.

  In a container without `/sys/.../media` or a dma-buf provider,
  `test/run_libcamera_virtual.sh` makes up for both:
  - it runs the test in a mount namespace with an empty media folder;
  - it preloads `test/udmabuf_shim.c`, a stand-in for `/dev/udmabuf` that
    hands libcamera its own memfd.

  On a Pi neither is needed: libcamera uses the CMA heap.
- `barcode_node_mqtt_test` (35). The program runs against a local
  mosquitto that requires client certificates, with certificates made by
  openssl. It checks:
  - every code arrives once, with seq 1..n and one boot;
  - the status order, and "offline" last;
  - the will after a SIGKILL;
  - a broker that starts late (the outbox holds the reads);
  - refusals, each with mbedTLS's certificate flags: a broker from another
    CA, an expired broker certificate (caught only because the Pi's build
    checks dates: a deliberate break without `MBEDTLS_HAVE_TIME_DATE`
    failed it), a certificate for another name, and the broker refusing a
    node from another CA;
  - the command-line refusals.

  It passed with the node built with ASan/UBSan, and with the node built
  for aarch64 and run under qemu.
- `vision_script_test` (47): `ScriptFilter` with programs from
  `test/scripts` (built by `build.sh` into `scripts_mpy.h`): the filter
  with no program, GTIN and lot labels, renumbering, a full queue, a
  program that fails (nothing sent after it), and a backtracking pattern
  stopped by the budget.
- `barcode_node_script_test` (11): the program with `--script` on the test
  images (only the accepted reads printed, labelled, numbered 1..n; the
  program's `print()` in the log; a failing program; a `.py` refused).
  `barcode_node_mqtt_test` sends one `--script` run through mosquitto too.
- `decode_bench_host_324` and `decode_bench_host_324_fast`: the bench at
  324x324, with tryHarder on and with the fast settings. They fail on any
  wrong or false read.

## Not verified

- Nothing has run on a Raspberry Pi, with a real camera, or against AWS
  IoT Core: no endpoint, no policy, no Amazon certificate.
- libcamera has run only with its virtual pipeline handler, on a PC.
  Raspberry Pi's pipeline, the Global Shutter Camera, exposure and gain
  control, and frame timing are untried. The sensor timestamp's clock is
  checked against CLOCK_MONOTONIC: a stamp more than 2 s off is replaced
  and counted.
- Decode times on a Pi, and reading printed labels (only images drawn by
  the test tool).
- The Coral decode bench: nothing has run on the board (see its README).
- The camera-sizing figures and the AWS steps are general knowledge.
- Scripts have run only on a PC; their speed on a Pi isn't measured.

## Next (phase 1 and after)

- A photoeye trigger on a GPIO (libgpiod).
- The node as a systemd service.
- Codes found by the Hailo in a wide view, and decoded from crops.
- Region of interest and exposure set from the cloud.
