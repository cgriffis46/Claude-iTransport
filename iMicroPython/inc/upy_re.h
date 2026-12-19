// What our patch to MicroPython's extmod/modre.c calls
// (patches/modre-imicropython.patch, applied by tools/gen_embed.sh).
// Implemented in src/upy_re.c, with MicroPython's headers.
#pragma once
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// The steps one match may take when the host sets none.
#define UPY_RE_DEFAULT_STEPS 100000u

// The pattern with {m}, {m,} and {m,n} written out (upy_re_expand.h);
// raises ValueError with the reason when it can't be. The pattern itself
// when it has no '{'; else a buffer on the VM's heap.
const char *upy_re_prepare(const char *pattern);

// A match starts: a fresh budget.
void upy_re_begin(void);
// One step of the matcher (each time it recurses: between two of them it
// runs at most the pattern's code once). Past the budget it raises
// RuntimeError("regex step budget exceeded"), which the program may catch.
void upy_re_step(void);

// The host (upy::Runner) before a program runs; 0 means the default.
void upy_re_set_max_steps(uint32_t steps);

#ifdef __cplusplus
}
#endif
