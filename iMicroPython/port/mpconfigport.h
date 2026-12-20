// iMicroPython: MicroPython's configuration for the embed port.
//
// Programs arrive precompiled (.mpy from mpy-cross 1.24.1, `pip install
// mpy-cross==1.24.1.post3`): no compiler, no REPL, no file system of
// MicroPython's own. One VM, run in one RTOS thread (no MicroPython threads).
//
// Changing this file changes the generated package: run
// tools/gen_embed.sh <micropython v1.24.1> and commit
// third_party/micropython_embed.

#include <port/mpconfigport_common.h>

#define MICROPY_CONFIG_ROM_LEVEL                (MICROPY_CONFIG_ROM_LEVEL_CORE_FEATURES)

// .mpy only: the compiler (~60 KB of code) stays on the PC.
#define MICROPY_ENABLE_COMPILER                 (0)
#define MICROPY_PERSISTENT_CODE_LOAD            (1)

#define MICROPY_ENABLE_GC                       (1)
#define MICROPY_PY_GC                           (1)

// Doubles: tags reach Python as doubles (iTagSource), and a float would
// round a DINT past 2^24 or a REAL setpoint of 0.1. Software doubles on a
// Cortex-M4F; the interpreter's own overhead is larger.
#define MICROPY_FLOAT_IMPL                      (MICROPY_FLOAT_IMPL_DOUBLE)
// Integers past the small-int range (2^30 on a 32-bit MCU) as 64 bits.
#define MICROPY_LONGINT_IMPL                    (MICROPY_LONGINT_IMPL_LONGLONG)

// Messages that tell the user what went wrong, with line numbers.
#define MICROPY_ERROR_REPORTING                 (MICROPY_ERROR_REPORTING_NORMAL)
#define MICROPY_ENABLE_SOURCE_LINE              (1)

// prog stop: an abort Python can't catch (bare except included).
#define MICROPY_ENABLE_VM_ABORT                 (1)
// A recursion that would overflow the thread's stack raises RuntimeError.
#define MICROPY_STACK_CHECK                     (1)
// A MemoryError can still be raised (with a message) when the heap is full.
#define MICROPY_ENABLE_EMERGENCY_EXCEPTION_BUF  (1)
#define MICROPY_EMERGENCY_EXCEPTION_BUF_SIZE    (256)

// Our own HAL (upy_port.c): print goes to the host, never printf.
#define MICROPY_PY_SYS_STDFILES                 (0)
#define MICROPY_PY_IO                           (0)
#define MICROPY_HELPER_REPL                     (0)
#define MICROPY_PY_BUILTINS_INPUT               (0)
#define MICROPY_PY_BUILTINS_HELP                (0)

// `import` finds built-in modules only (plc, gc, math...): a program is one
// .mpy. Imports from the flash would need MicroPython's file reader.
#define MICROPY_ENABLE_EXTERNAL_IMPORT          (0)

// re (extmod/modre.c on lib/re1.5), with our patch
// (patches/modre-imicropython.patch): {m}, {m,}, {m,n} written out before a
// pattern compiles (src/upy_re_expand.c) and a step budget on each match
// (src/upy_re.c). groups(), span()/start()/end(), sub() and split() too.
#define MICROPY_PY_RE                           (1)
#define MICROPY_PY_RE_MATCH_GROUPS              (1)
#define MICROPY_PY_RE_MATCH_SPAN_START_END      (1)
#define MICROPY_PY_RE_SUB                       (1)

// sys.platform
#define MICROPY_PY_SYS_PLATFORM                 "imicropython"
