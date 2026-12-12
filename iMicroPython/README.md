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
`micropython`; floats are doubles. Not available: `import` of other files
(a program is one file), `input()`, the REPL, files, `time`
(use `plc.ticks_ms()`/`plc.sleep_ms()`), threads.

A stop (from the console) ends the program at its next branch or `plc` call,
even inside `try`/`except`. An exception the program doesn't catch ends it;
its traceback goes to the log.

Nothing that keeps a person safe may depend on a program: interlocks stay in
the firmware.

## Compiling

```
pip install mpy-cross==1.24.1.post3
mpy-cross main.py            # writes main.mpy
```

Only mpy-cross 1.24.1 matches this VM; another version's file is refused as
"incompatible .mpy". The .mpy goes to the board with the console's `prog`
commands (to come).

## For the firmware

`upy::Runner` (`inc/MpRunner.h`) runs one program in the calling thread:
`run(mpy, len, heap, heapBytes, stackTop, stackLimit)`, `requestStop()` from
any thread, `stats()`, `lastError()`. Hooks in `upy::Config`: the clock, the
thread's sleep and an optional wake, print, the tags (`idisplay::iTagSource`,
a view of the program's own), an audit of every write, a check-in per pass,
and a fatal hook.

`third_party/micropython_embed` is generated: after changing
`port/mpconfigport.h` or the `plc` module's names, run
`sh tools/gen_embed.sh <micropython v1.24.1 checkout>` and commit the result.
Its `port/*.c` aren't compiled (`src/upy_port.c` replaces them).
