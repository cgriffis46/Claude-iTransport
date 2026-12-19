# Decode bench on the Coral Dev Board Micro

A decode-only test of iVision on the Coral Dev Board Micro (NXP i.MX RT1176:
a Cortex-M7 and an M4, 64 MB of SDRAM, a 324×324 camera; Coral's coralmicro
SDK on FreeRTOS). It has no network. Before anything else is ported, it
answers one question: can ZXing-C++ on the M7 read the codes the Pi node
reads, from this camera, and how fast?

The board's Edge TPU is not used yet. It would come in later, to find codes
in a wider view, as the Hailo does in the Pi node's plan.

## What it does

Everything goes to the USB serial console, at 115200 baud.

1. **Exception check.** ZXing reports errors by throwing, so the app first
   throws inside ZXing twice and catches both: `exception checks passed: 2
   of 2`. With fewer, the board's C++ runtime can't unwind (see below), and
   ZXing will abort on the first damaged code it sees.
2. **The bench.**
   - The test images, `iVision/test/images/*.pgm`, are copied to the board's
     filesystem as `/ivision/` by flashtool.
   - Each image is scaled to 150, 125, 100, 75, 60 and 50 % and centred in a
     324×324 frame.
   - Each frame is decoded by the same `DecodeBench` code that
     `decode_bench_host` runs on a PC, so the lines can be compared one for
     one.
   - This runs twice: once with tryHarder on, once with the fast settings.
     Then a grey frame and four noise frames are decoded; any read there is a
     false read.
   - The heap and the bench task's stack use are printed at the end.
3. **Live.**
   - The camera streams grey (Y8) 324×324 frames, and every frame is
     decoded.
   - Each new read is printed with its decode time.
   - Every 5 s a summary line gives fps, the decode mean and maximum, the
     frame-grab time, reads, failures, exceptions that escaped ZXing, and
     stack use.
   - The User button switches between tryHarder and the fast settings.
   - The User LED is on while the last frame had a code in it.

A bench line reads:

```
ean13.pgm       100% 230x80   read   EAN-13   med 1.534 ms  min 1.510  max 1.562
```

- The outcome is one of `read`, `MISSED`, `WRONG` (another text or format),
  `none` (an empty frame, as expected) or `FALSE` (a read from an empty
  frame).
- `unstable` is added when repeated decodes of the same frame disagreed.
- `too big for the frame` means the scaled image is larger than 324×324.

The times above are from an x86-64 PC. The M7's times are what the bench is
for.

## What the PC found at 324×324 (the same images, the same code)

The totals are 43 cases: 30 read, 8 missed, 0 wrong, 5 empty frames with
nothing read, and 0 false reads. The results were the same with tryHarder on
and with the fast settings.

- Codes read at their original size, about 2 pixels a module.
- Below about 1.5 pixels a module, a read depends on where the bars fall on
  the pixel grid. For example, EAN-13 missed at 60 % but read at 50 %.
- Code 128 and Code 39 don't fit in 324 pixels at 100 %. At 324×324 such a
  code must fill most of the view.
- QR read at every scale tried, down to 66×66 pixels.
- Decode time on the PC was 1.3–1.6 ms a frame, and 3.6 ms for a noise
  frame.

## Building

You need coralmicro (checked at commit 4eddce7, with its submodules) and
ZXing-C++ v2.3.0. coralmicro's own setup downloads Arm GCC 9-2020-q2 into
`third_party/toolchain-linux`. The build uses Coral's toolchain file.

```bash
cmake -S iVision/examples/coralmicro/decode_bench -B build-coral \
      -DCORALMICRO_DIR=<coralmicro> -DZXING_DIR=<zxing-cpp>
```

```bash
cmake --build build-coral -j8
```

Flash and run (the board on USB):

```bash
python3 <coralmicro>/scripts/flashtool.py --build_dir build-coral --elf_path build-coral/decode_bench
```

Then open the board's serial port (`/dev/ttyACM0` on Linux, a COM port on
Windows) at 115200 baud.

Notes:

- coralmicro's `a71ch-crypto-support` submodule comes from
  coral.googlesource.com. Only coralmicro's arduino and testlib libraries
  use it. Where that host is out of reach, a `libs/CMakeLists.txt` that adds
  it only when present is enough for this app.

### What the build changes from Coral's defaults, and why

- ZXing is compiled with `-fexceptions -frtti`, because it throws and its
  PDF417 reader uses `dynamic_cast`. Coral compiles everything else with
  both off.
  - Both are switched on for this target only.
  - `decode_bench.cc` catches anything that escapes ZXing (`CatchingDecoder`)
    and counts it.
- ZXing is built with `NDEBUG`. Without it, `HybridBinarizer` compiles a
  debug `ofstream`, which pulls in iostreams.
- PIC is off for ZXing. A global offset table is pointless on an MCU.
- `zxing_single_thread_once.h` is force-included in ZXing's C++ files. The
  toolchain's libstdc++ is single-threaded and has no
  `std::once_flag`/`call_once`. The stand-in sets its flag only after the
  function returns, as the standard's does.
- **The full `libsupc++.a`, not newlib-nano's.**
  - `--specs=nano.specs` swaps `-lsupc++` for `libsupc++_nano`, which is
    built without exceptions. Its `__cxa_throw` has no unwind table
    (`.ARM.exidx`), so the first throw goes straight to `std::terminate`.
  - The CMake file finds the full library by path (`-print-file-name`) and
    links it before the nano one.
- `decode_bench.cc` defines `__gnu_cxx::__verbose_terminate_handler`.
  The full library's own handler names the escaped exception's type through
  the C++ demangler, 32 KB that overflowed ITCM with Arm's toolchain. Defined
  in the app, neither is linked.
- The linker script `decode_bench_cm7_ram.ld` is Coral's, with two
  sections added:
  - ZXing's code and constants go to OCRAM, because ITCM is 253 KB.
  - libstdc++'s locale and stream members go to SDRAM.

Sizes built here with Arm GCC 9-2020-q2, Coral's own toolchain:

| Section | Size | Where |
| --- | --- | --- |
| `.text` | 223 KB | ITCM (253 KB) |
| `.zxing` | 315 KB | OCRAM |
| `.cxx_streams` | 111 KB | SDRAM |
| `.data` | 12 KB | |
| `.bss` | 100 KB | |

The ELF's unwind index (`__exidx_start`..`__exidx_end`, in ITCM) has
entries for `__cxa_throw` and for 568 ZXing functions in OCRAM. The
libstdc++ members in SDRAM have none: newlib-nano's libstdc++ is built
without exceptions, and nothing throws through them.

The images reach the board through `ivision_bench_images.data`, which lists
the files for flashtool. flashtool's own filesystem builder, run here with
its USB imports stubbed out, placed all nine files under `/ivision/`.

## The check without a board (QEMU)

`qemu/` builds the same ZXing and `DecodeBench`, with Coral's compiler
flags, for QEMU's `mps2-an500`, a Cortex-M7 machine. It runs the exception
check and both bench passes over semihosting. `run_qemu_check.sh` then
compares the lines with `decode_bench_host`'s, leaving out the times.

```bash
cmake -S iVision/examples/coralmicro/decode_bench/qemu -B build-qemu \
      -DCMAKE_TOOLCHAIN_FILE=iVision/examples/coralmicro/decode_bench/qemu/arm-gcc9.cmake \
      -DARM_GCC_DIR=<arm-none-eabi-gcc folder holding bin/> -DZXING_DIR=<zxing-cpp>
```

```bash
cmake --build build-qemu -j8
```

```bash
sh iVision/examples/coralmicro/decode_bench/qemu/run_qemu_check.sh \
   <build>/decode_bench_host build-qemu/bench_qemu iVision/test/images
```

With Arm GCC 9-2020-q2 (and with xPack GCC 10.3.1-2.3) the check prints:
`Cortex-M7 (QEMU) and PC agree: 113 lines`. Both exception checks pass,
and no exception escapes ZXing.

As a deliberate break, the same build without the full `libsupc++` failed
with each of those toolchains: the first throw ended in `std::terminate`,
and the comparison failed.

QEMU's layout is flat: code from 0, data in RAM. The board's split across
ITCM, OCRAM and SDRAM is checked only by the unwind index above.

## Not verified

- **Nothing has run on the board.** That includes the camera, the button,
  the LED and the M7's decode times.
- Toolchains: only Arm's 9-2020-q2 works for the board.
  - xPack GCC 9.3.1-1.1's full `libsupc++` has no unwind table for
    `__cxa_throw`, so ZXing can't throw with it. Don't use it in place of
    Arm's.
  - GCC 10 doesn't compile Coral's own sources (`gpio.h` and `led.cc` miss
    includes).
- The camera's orientation (`k270`), exposure, and the frame-grab time.
- The bench task's 64 KB stack is a guess; the bench prints what it used.
