// {m}, {m,}, {m,n} for MicroPython's re (lib/re1.5), which has none: a
// pattern is rewritten into what re1.5 knows before it is compiled.
//
//   X{3}      XXX
//   X{2,}     XXX*
//   X{2,4}    XX(?:X(?:X)?)?        nested: no backtracking blow-up on a miss
//   X{2,4}?   XX(?:X(?:X)??)??      lazy
//   X{0}      (nothing)
//
// X is one atom as re1.5 reads it: a character, an escape (\d, \.), a class
// ([0-9A-F]) or a group. A group that captures (or holds one that does)
// takes only {1}: copies of it would capture in one copy only, where CPython
// keeps the last time round that set it, so (a){3} is refused (write
// (?:a){3}, or (a{3}) to capture all three). A '{' that doesn't open a
// quantifier ({}, {x}) is an ordinary character, as in CPython. A
// quantifier after a quantifier (a{2}*, a*{2}) or with nothing before it is
// refused, as CPython does. A quantifier on a group that holds nothing
// once X{0} is gone ((?:a{0})+) goes too: re1.5 refuses one there.
//
// The pattern is read as re1.5 reads it (escapes, classes with their ranges,
// (?: groups), so the rewrite leaves everything else as it was. re1.5's own
// limits stay: jumps reach 127 bytes of its code, so a wide range of a long
// atom (.{0,60}) or a long left side of '|' is "error in regex"; \n, \t and
// \b are the letters n, t and b; no lookarounds or backreferences.
//
// Pure C, no MicroPython: the host test runs it on its own.
#pragma once
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

// The most a count may be, and the most an expanded pattern may hold.
#define UPY_RE_MAX_COUNT 1000
#define UPY_RE_EXPANDED_MAX 1024

typedef enum {
    UPY_RE_OK = 0,
    UPY_RE_TOO_LONG,            // the expansion needs more than cap bytes
    UPY_RE_NOTHING_TO_REPEAT,   // {2} at the start, after '(', '|', '^'...
    UPY_RE_MULTIPLE_REPEAT,     // a{2}*, a*{2}, a{2}{3}
    UPY_RE_BAD_RANGE,           // {4,2}
    UPY_RE_COUNT_TOO_BIG,       // past UPY_RE_MAX_COUNT
    UPY_RE_GROUP_REPEAT,        // a capturing group with any {m,n} but {1}
    UPY_RE_UNBALANCED,          // a '(' without ')' or the other way round
    UPY_RE_TRAILING_BACKSLASH,
    UPY_RE_UNTERMINATED_CLASS,  // '[' without ']'
    UPY_RE_UNSUPPORTED_GROUP,   // (?= (?! (?P< ...: only (?: is re1.5's
} upy_re_error_t;

// Writes the expansion of the NUL-ended pattern into out (cap bytes, NUL
// included) and its length into *out_len. scratch: cap bytes the expander
// may use. On an error out holds nothing useful.
upy_re_error_t upy_re_expand(const char *pattern, char *out, size_t cap, char *scratch, size_t *out_len);

// A short English text for an error ("nothing to repeat"...).
const char *upy_re_error_text(upy_re_error_t e);

#ifdef __cplusplus
}
#endif
