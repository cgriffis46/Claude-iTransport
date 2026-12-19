// The VM's side of re's two additions (upy_re.h): the {m,n} rewrite on
// compile and the step budget of a match. C: these raise by longjmp.
#include <string.h>
#include "py/runtime.h"
#include "upy_re.h"
#include "upy_re_expand.h"

static uint32_t s_max_steps = UPY_RE_DEFAULT_STEPS;
static uint32_t s_steps_left = UPY_RE_DEFAULT_STEPS;

void upy_re_set_max_steps(uint32_t steps) {
    s_max_steps = steps != 0 ? steps : UPY_RE_DEFAULT_STEPS;
}

void upy_re_begin(void) {
    s_steps_left = s_max_steps;
}

void upy_re_step(void) {
    if (s_steps_left == 0) {
        mp_raise_msg(&mp_type_RuntimeError, MP_ERROR_TEXT("regex step budget exceeded"));
    }
    s_steps_left--;
}

// Every pattern goes through the expander, braces or not: it also checks
// what re1.5 would take quietly or refuse without a reason (a stray ')' is
// ignored there, the rest of the pattern with it).
const char *upy_re_prepare(const char *pattern) {
    // Output and scratch in one block, given back at once when the pattern
    // needs no rewrite; otherwise garbage once it is compiled.
    char *buf = m_new(char, 2 * UPY_RE_EXPANDED_MAX);
    size_t len = 0;
    upy_re_error_t e = upy_re_expand(pattern, buf, UPY_RE_EXPANDED_MAX, buf + UPY_RE_EXPANDED_MAX, &len);
    if (e != UPY_RE_OK) {
        m_del(char, buf, 2 * UPY_RE_EXPANDED_MAX);
        mp_raise_msg_varg(&mp_type_ValueError, MP_ERROR_TEXT("error in regex: %s"), upy_re_error_text(e));
    }
    if (strchr(pattern, '{') == NULL) {
        m_del(char, buf, 2 * UPY_RE_EXPANDED_MAX);
        return pattern;
    }
    return buf;
}
