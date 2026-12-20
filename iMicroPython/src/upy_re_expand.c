// {m,n} written out for re1.5 (upy_re_expand.h). The pattern is read as
// re1.5's compilecode.c reads it (lib/re1.5, MicroPython v1.24.1): an escape
// is two characters, a class runs to the first ']' its own loop stops at,
// "(?:" opens a group that doesn't capture, any other '(' one that does.
#include "upy_re_expand.h"
#include <string.h>

typedef struct {
    const char *p;      // the next character of the pattern
    char *out;
    size_t pos;
    size_t cap;         // out's size, the NUL included
    char *scratch;
    upy_re_error_t err;
} xp_t;

// re1.5's MATCH_NAMED_CLASS_CHAR: d D s S w W.
static int named_class(char c) {
    return ((c | 0x20) == 'd') || ((c | 0x24) == 'w');
}

static int put(xp_t *x, const char *s, size_t n) {
    if (x->err != UPY_RE_OK) {
        return 0;
    }
    if (n >= x->cap - x->pos) {   // room for the NUL too
        x->err = UPY_RE_TOO_LONG;
        return 0;
    }
    memcpy(x->out + x->pos, s, n);
    x->pos += n;
    return 1;
}

// p at '['; returns the first character past the class, or NULL. As
// compilecode.c: '^' first, then up to ']' (so "[]" is an empty class), an
// escape takes the next character, "a-z" skips two unless "-]".
static const char *skip_class(const char *p) {
    p++;
    if (*p == '^') {
        p++;
    }
    while (*p != ']') {
        char c = *p;
        if (c == '\\') {
            p++;
            c = *p;
            if (named_class(c)) {
                p++;
                continue;
            }
        }
        if (c == 0) {
            return NULL;
        }
        if (p[1] == '-' && p[2] != ']') {
            p += 2;
        }
        p++;
    }
    return p + 1;
}

// An atom's text (already expanded) copied into the output; returns how many
// capturing groups it holds. The text came out of this expander, so it is
// well formed.
static int copy_atom(xp_t *x, const char *t, size_t len) {
    int caps = 0;
    size_t i = 0;
    while (i < len) {
        char c = t[i];
        if (c == '\\') {
            put(x, t + i, 2);
            i += 2;
        } else if (c == '[') {
            const char *e = skip_class(t + i);
            size_t n = (size_t)(e - (t + i));
            put(x, t + i, n);
            i += n;
        } else {
            if (c == '(' && !(i + 2 < len && t[i + 1] == '?' && t[i + 2] == ':')) {
                caps++;
            }
            put(x, t + i, 1);
            i++;
        }
    }
    return caps;
}

static int count_caps(const char *t, size_t len) {
    xp_t probe = { NULL, NULL, 0, 0, NULL, UPY_RE_OK };
    // A probe with no room: put() fails on its first byte and writes nothing;
    // only the count is wanted. err set first so put() returns at once.
    probe.err = UPY_RE_TOO_LONG;
    return copy_atom(&probe, t, len);
}

// p just past '{'. A quantifier is {m}, {m,}, {,n}, {m,n} or {,}; anything
// else is a literal '{' (returns 0). Counts past UPY_RE_MAX_COUNT set
// *too_big.
static int parse_braces(const char *p, unsigned *lo, unsigned *hi, int *unbounded, const char **end, int *too_big) {
    unsigned a = 0, b = 0;
    int have_a = 0, have_b = 0, comma = 0;
    *too_big = 0;
    while (*p >= '0' && *p <= '9') {
        a = a * 10 + (unsigned)(*p - '0');
        if (a > UPY_RE_MAX_COUNT) {
            *too_big = 1;
            a = UPY_RE_MAX_COUNT + 1;
        }
        have_a = 1;
        p++;
    }
    if (*p == ',') {
        comma = 1;
        p++;
        while (*p >= '0' && *p <= '9') {
            b = b * 10 + (unsigned)(*p - '0');
            if (b > UPY_RE_MAX_COUNT) {
                *too_big = 1;
                b = UPY_RE_MAX_COUNT + 1;
            }
            have_b = 1;
            p++;
        }
    }
    if (*p != '}' || (!have_a && !comma)) {
        return 0;
    }
    *lo = have_a ? a : 0;
    *hi = comma ? b : a;
    *unbounded = comma && !have_b;
    *end = p + 1;
    return 1;
}

// The atom at out[at..pos) repeated lo..hi times (or lo.. when unbounded).
static void repeat(xp_t *x, size_t at, unsigned lo, unsigned hi, int unbounded, int lazy) {
    size_t len = x->pos - at;
    memcpy(x->scratch, x->out + at, len);
    const char *t = x->scratch;
    x->pos = at;
    const int caps = count_caps(t, len);
    const int ranged = unbounded || hi > lo;
    // A group repeated would capture in one copy only, where CPython keeps
    // the last time round that set it: not the same, so only {1}.
    if (caps > 0 && (ranged || lo != 1)) {
        x->err = UPY_RE_GROUP_REPEAT;
        return;
    }
    if (!ranged) {
        for (unsigned i = 0; i < lo; i++) {
            copy_atom(x, t, len);
        }
        return;
    }
    for (unsigned i = 0; i < lo; i++) {
        copy_atom(x, t, len);
    }
    if (unbounded) {
        copy_atom(x, t, len);
        put(x, lazy ? "*?" : "*", lazy ? 2 : 1);
        return;
    }
    for (unsigned i = lo; i < hi; i++) {
        put(x, "(?:", 3);
        copy_atom(x, t, len);
    }
    for (unsigned i = lo; i < hi; i++) {
        put(x, lazy ? ")??" : ")?", lazy ? 3 : 2);
    }
}

// An atom that compiles to nothing in re1.5: groups that don't capture
// around nothing, "(?:)", "(?:(?:))" (left by X{0} inside them). re1.5
// refuses a quantifier on it ("nothing to repeat"); any repeat of it
// matches the empty string, which it does alone, so the quantifier goes.
static int empty_atom(const char *t, size_t len) {
    size_t i = 0;
    while (i < len) {
        if (i + 2 < len && t[i] == '(' && t[i + 1] == '?' && t[i + 2] == ':') {
            i += 3;
        } else if (t[i] == ')') {
            i++;
        } else {
            return 0;
        }
    }
    return 1;
}

// A sequence of atoms, up to the end or a ')' (left for the caller).
static void expand_seq(xp_t *x, int depth) {
    long atom = -1;       // where the last atom starts in out; -1: none to repeat
    int quantified = 0;   // the last thing was a quantifier
    while (x->err == UPY_RE_OK && *x->p != 0) {
        const char c = *x->p;
        if (c == ')') {
            if (depth == 0) {
                x->err = UPY_RE_UNBALANCED;
            }
            return;
        }
        if (c == '*' || c == '+' || c == '?') {
            if (quantified) {
                x->err = UPY_RE_MULTIPLE_REPEAT;
                return;
            }
            if (atom < 0) {
                x->err = UPY_RE_NOTHING_TO_REPEAT;
                return;
            }
            const int drop = empty_atom(x->out + atom, x->pos - (size_t)atom);
            if (!drop) {
                put(x, x->p, 1);
            }
            x->p++;
            if (*x->p == '?') {   // lazy
                if (!drop) {
                    put(x, x->p, 1);
                }
                x->p++;
            }
            atom = -1;
            quantified = 1;
            continue;
        }
        if (c == '{') {
            unsigned lo, hi;
            int unbounded, too_big;
            const char *end;
            if (parse_braces(x->p + 1, &lo, &hi, &unbounded, &end, &too_big)) {
                if (quantified) {
                    x->err = UPY_RE_MULTIPLE_REPEAT;
                    return;
                }
                if (atom < 0) {
                    x->err = UPY_RE_NOTHING_TO_REPEAT;
                    return;
                }
                if (too_big) {
                    x->err = UPY_RE_COUNT_TOO_BIG;
                    return;
                }
                if (!unbounded && hi < lo) {
                    x->err = UPY_RE_BAD_RANGE;
                    return;
                }
                x->p = end;
                int lazy = 0;
                if (*x->p == '?') {
                    lazy = 1;
                    x->p++;
                }
                if (!empty_atom(x->out + atom, x->pos - (size_t)atom)) {
                    repeat(x, (size_t)atom, lo, hi, unbounded, lazy);
                }
                atom = -1;
                quantified = 1;
                continue;
            }
            // A literal '{': an atom of its own, as below.
        }
        quantified = 0;
        if (c == '|' || c == '^' || c == '$') {
            put(x, x->p, 1);
            x->p++;
            atom = -1;
            continue;
        }
        atom = (long)x->pos;
        if (c == '\\') {
            if (x->p[1] == 0) {
                x->err = UPY_RE_TRAILING_BACKSLASH;
                return;
            }
            put(x, x->p, 2);
            x->p += 2;
        } else if (c == '[') {
            const char *e = skip_class(x->p);
            if (e == NULL) {
                x->err = UPY_RE_UNTERMINATED_CLASS;
                return;
            }
            put(x, x->p, (size_t)(e - x->p));
            x->p = e;
        } else if (c == '(') {
            if (x->p[1] == '?') {
                if (x->p[2] != ':') {
                    x->err = UPY_RE_UNSUPPORTED_GROUP;
                    return;
                }
                put(x, x->p, 3);
                x->p += 3;
            } else {
                put(x, x->p, 1);
                x->p++;
            }
            expand_seq(x, depth + 1);
            if (x->err != UPY_RE_OK) {
                return;
            }
            if (*x->p != ')') {
                x->err = UPY_RE_UNBALANCED;
                return;
            }
            put(x, x->p, 1);
            x->p++;
        } else {
            put(x, x->p, 1);
            x->p++;
        }
    }
}

upy_re_error_t upy_re_expand(const char *pattern, char *out, size_t cap, char *scratch, size_t *out_len) {
    xp_t x = { pattern, out, 0, cap, scratch, UPY_RE_OK };
    if (cap == 0) {
        return UPY_RE_TOO_LONG;
    }
    expand_seq(&x, 0);
    if (x.err != UPY_RE_OK) {
        out[0] = 0;
        return x.err;
    }
    out[x.pos] = 0;
    if (out_len != NULL) {
        *out_len = x.pos;
    }
    return UPY_RE_OK;
}

const char *upy_re_error_text(upy_re_error_t e) {
    switch (e) {
        case UPY_RE_OK: return "ok";
        case UPY_RE_TOO_LONG: return "pattern too long once {m,n} is written out";
        case UPY_RE_NOTHING_TO_REPEAT: return "nothing to repeat";
        case UPY_RE_MULTIPLE_REPEAT: return "multiple repeat";
        case UPY_RE_BAD_RANGE: return "min repeat greater than max repeat";
        case UPY_RE_COUNT_TOO_BIG: return "repeat count too big";
        case UPY_RE_GROUP_REPEAT: return "a capturing group can't take {m,n}: use (?:...)";
        case UPY_RE_UNBALANCED: return "unbalanced parenthesis";
        case UPY_RE_TRAILING_BACKSLASH: return "trailing backslash";
        case UPY_RE_UNTERMINATED_CLASS: return "unterminated character set";
        case UPY_RE_UNSUPPORTED_GROUP: return "only (?:...) groups are supported";
    }
    return "error";
}
