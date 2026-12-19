# iMicroPython

MicroPython (v1.24.1, its embed port) as the PLC's interpreter: a user's
program, precompiled on the PC, runs in one RTOS thread and reaches the PLC's
tags through the `plc` module. MicroPython is MIT licensed
(`third_party/micropython_embed/LICENSE`).

## Writing a program

```python
import plc

level = plc.Tag("tank_level")     # ValueError at start if there's no such tag
pump = plc.Tag("pump_run")

while True:
    pump.set(level.get() < 40.0)
    plc.cycle()                    # the end of a pass
    plc.sleep_ms(100)              # give the CPU back
```

There is no scan cycle: the program loops by itself. Each `plc.cycle()` ends a
pass; a pass longer than the firmware's budget (the time between two
`cycle()` calls, less the time in `plc.sleep_ms()`) is logged and counted, and
the program carries on. Keep passes short and sleep in every loop: the thread
runs below the PLC's own, but a loop that never sleeps starves everything at
its priority and below.

| Call | What it does |
| --- | --- |
| `plc.Tag(name)` | A tag by name; `ValueError` if there's none |
| `tag.get()` | `bool` for a Bool tag; a number as `int` when whole (exact within 2^53) or `float`; `None` if it can't be read now |
| `tag.set(v)` | `bool`, `int` or `float`; `False` if refused (read-only, a value the tag can't hold exactly, not allowed) |
| `tag.name()` | The tag's name |
| `plc.read(name)`, `plc.write(name, v)` | The same without a `Tag` (looked up each time; `None`/`False` if there's no such tag) |
| `plc.cycle()` | The end of a pass |
| `plc.sleep_ms(ms)` | Sleeps; a stop ends it |
| `plc.ticks_ms()`, `plc.ticks_diff(a, b)` | A 30-bit millisecond counter and its wrapped difference |

Also built in: `gc`, `math`, `sys`, `collections`, `struct`, `array`,
`micropython`, `re` (below); floats are doubles. Not available: `import` of other files
(a program is one file), `input()`, the REPL, files, `time`
(use `plc.ticks_ms()`/`plc.sleep_ms()`), threads.

A stop (from the console) ends the program at its next branch or `plc` call,
even inside `try`/`except`. An exception the program doesn't catch ends it;
its traceback goes to the log.

Nothing that keeps a person safe may depend on a program: interlocks stay in
the firmware.

## Regular expressions

`re` is MicroPython's (re1.5): `compile`, `match`, `search`, `sub`, `split`,
groups, `span`/`start`/`end`. Use raw strings (`r"..."`). What it knows:
`.` `[]` `[^]` `*` `+` `?` (and lazy `*?` `+?` `??`), `|`, `()`, `(?:)`, `^`,
`$`, `\d \D \w \W \s \S`. What it doesn't, unlike CPython:

- `\n`, `\t` and `\b` mean the letters n, t and b; no look-ahead or
  look-behind, no named groups, no back-references, no flags.
- `{m}`, `{m,}`, `{m,n}`, `{,n}` (and lazy `{m,n}?`) work, added here: each is
  spelt out before re1.5 compiles it, at most 1000 a count and 1024
  characters once spelt out (`ValueError: error in regex: ...` past that).
- A group that captures can't take a count: `(ab){3}` is refused (CPython
  keeps only the last copy's match, which this can't), `(?:ab){3}` works.
- Every match has a step budget (the firmware's `Config::regexMaxSteps`,
  100000 by default): a pattern that backtracks without end, such as
  `(a*)*b`, raises `RuntimeError("regex step budget exceeded")` instead of
  hanging the thread. A program can catch it.

Checked against CPython: `test/re_check.py` feeds 20000 random patterns and
subjects through this VM and through CPython's `re` and compares every
group's span; seeds 1..10 agreed in all cases but the documented refusals and
the budget stops (empty loops such as `(a*)*`).

## Barcodes

Where the firmware has a code source (iVision's `barcode_node --script`),
the `barcode` module hands the program each code read:

```python
import barcode, re

gtin = re.compile(r"^\d{12,14}$")

while True:
    code = barcode.next()          # waits for the next code
    if gtin.match(code.text):
        barcode.accept(code, "gtin")
```

| Call | What it does |
| --- | --- |
| `barcode.next()` | The next code; waits for one (a stop still ends the program) |
| `barcode.next(ms)` | The same, `None` after `ms` milliseconds |
| `code.text`, `code.format` | The text (ZXing's human-readable form) and format name (`"EAN-13"`, `"QRCode"`...) |
| `code.seq`, `code.trigger`, `code.t_ms`, `code.utc_ms`, `code.truncated` | The node's numbers for the read |
| `barcode.accept(code[, label])` | Sends that read on, with an optional label (32 characters, no control characters); `False` if it's too old to send |

A code the program doesn't accept goes nowhere. Without a code source every
`barcode` call raises `RuntimeError`.

## Compiling

```
pip install mpy-cross==1.24.1.post3
mpy-cross main.py            # writes main.mpy
```

Only mpy-cross 1.24.1 matches this VM; another version's file is refused as
"incompatible .mpy".

## Putting it on the board

At the serial console (logged in), with iDisplay's upload tool:

```
pip install pyserial
python3 iDisplay/terminal/tools/prog_upload.py main.py --port COM5 --user admin --run
```

It compiles a `.py` with mpy-cross, logs in if the shell isn't (the password
is asked for and never stored, printed or logged; `--password-env NAME` for
scripts), sends the program and, with `--run`, starts it. `--print` writes the
lines to paste by hand instead (only into a firmware built with
`XSHELL_RX_BYTES` 256: pasted lines arrive faster than the shell's 64 byte
default can take).

The console's commands:

| Command | Who | What |
| --- | --- | --- |
| `prog` or `prog list` | anyone logged in | the programs stored, with sizes |
| `prog status` | anyone logged in | what runs, for how long, passes and overruns, tags read and written, heap, the last error |
| `prog run <name>` | operator | starts it (one program at a time) |
| `prog stop` | operator | stops it (at its next branch or `plc` call) |
| `prog put <name> <bytes> <crc32>` | admin | an upload, by hand: base64 lines, each answered `ok <bytes so far>`, then a line with `.`; saved only if the length and the CRC-32 (zlib's, 8 hex digits) match; Ctrl-C cancels; 30 s without a line ends it |
| `prog rm <name>` | admin | removes it (not while it loads) |

Names are 1 to 24 letters, digits, `_` or `-`. A program is saved whole or not
at all (a power cut keeps the old version). The running program can be
replaced: the new version runs from the next `prog run`.

## For the firmware

`upy::Runner` (`inc/MpRunner.h`) runs one program in the calling thread:
`run(mpy, len, heap, heapBytes, stackTop, stackLimit)`, `requestStop()` from
any thread, `stats()`, `lastError()`. Hooks in `upy::Config`: the clock, the
thread's sleep and an optional wake, print, the tags (`idisplay::iTagSource`,
a view of the program's own), an audit of every write, a check-in per pass,
and a fatal hook.

`upy::xMpThread` (`hw/freertos`, CMSIS-RTOS2) is the program's thread: it
waits for `start(name)`, loads the program from an `iProgramStore`, runs it and
waits again; `stop()` and `start()` only ask, from any thread; `status()`
for the console. It calls `onCycle` every `idleCheckMs` while idle, so a
watchdog sees it. `LittleFsProgramStore` (`storage/`) keeps programs as
`/prog/<name>.mpy` on LittleFS (`LITTLEFS_DIR`), each upload written to a
`.part` and renamed. `ProgramConsole` puts a store and a thread behind xShell's
`prog` commands (`xShell::setPrograms()`).

`third_party/micropython_embed` is generated: after changing
`port/mpconfigport.h` or the `plc` module's names, run
`sh tools/gen_embed.sh <micropython v1.24.1 checkout>` and commit the result.
Its `port/*.c` aren't compiled (`src/upy_port.c` replaces them). The script
also copies `extmod/modre.c` and `lib/re1.5` and applies `patches/`: the
step budget and pattern expansion (`modre-imicropython.patch`, calling
`src/upy_re.c` and `src/upy_re_expand.c`) and 16-bit jumps in re1.5
(`re1.5-wide-jumps.patch`: its 8-bit ones refused `[0-9A-Za-z]{1,20}`).

Codes reach a program through `upy::iCodeSource` (`inc/iCodeSource.h`,
`Config::codes`): `next(code, waitMs)` and `accept(token, label)`. Without a wake
hook the runner waits in `sliceMs` slices so a stop is seen; time waiting counts as sleep,
not as the pass.
