// The `plc` module: what a user program sees of the PLC.
//
//   import plc
//   pump = plc.Tag("pump1_run")   # ValueError at once if there's no such tag
//   level = plc.Tag("tank_level")
//   while True:
//       pump.set(level.get() < 40.0)
//       plc.cycle()               # end of a pass: overrun check, check-in
//       plc.sleep_ms(100)         # give the CPU back to the RTOS
//
// Values: a Bool tag is a bool; a number is an int when it is whole (within
// 2^53, so a DINT counter stays exact) and a float otherwise; a tag that
// can't be read now is None. set() takes a bool, an int or a float and
// returns False when the source refuses it (read-only, a value the tag's
// type can't hold exactly, a write the application doesn't allow).
//
// Everything here is C: MicroPython raises exceptions by longjmp (nlr), which
// must never cross a C++ frame. The host (upy_host.h, MpRunner.cpp) returns
// status codes and never raises.

#include <math.h>
#include <string.h>
#include "py/runtime.h"
#include "py/obj.h"
#include "py/objint.h"
#include "upy_host.h"

typedef struct _plc_tag_obj_t {
    mp_obj_base_t base;
    int32_t handle;
    mp_obj_t name;
} plc_tag_obj_t;

// 2^53: the largest range in which every integer is a double exactly.
#define PLC_EXACT_INT (9007199254740992.0)

static mp_obj_t plc_value_to_obj(const upy_tag_value_t *v) {
    switch (v->kind) {
        case UPY_TAG_BOOL:
            return mp_obj_new_bool(v->b);
        case UPY_TAG_NUMBER: {
            double d = v->number;
            if (isfinite(d) && d == trunc(d) && fabs(d) <= PLC_EXACT_INT) {
                return mp_obj_new_int_from_ll((long long)d);
            }
            return mp_obj_new_float(d);
        }
        default:
            return mp_const_none;
    }
}

static void plc_obj_to_value(mp_obj_t o, upy_tag_value_t *v) {
    memset(v, 0, sizeof(*v));
    if (mp_obj_is_bool(o)) {
        v->kind = UPY_TAG_BOOL;
        v->b = mp_obj_is_true(o);
    } else if (mp_obj_is_int(o)) {
        // A small int (30 bits on a 32-bit MCU, 62 on a 64-bit PC) or a long
        // one (64 bits): a double holds it exactly only within 2^53.
        double d = mp_obj_is_small_int(o) ? (double)MP_OBJ_SMALL_INT_VALUE(o) : mp_obj_get_float(o);
        if (fabs(d) > PLC_EXACT_INT) {
            mp_raise_msg(&mp_type_OverflowError, MP_ERROR_TEXT("int too big for a tag"));
        }
        v->kind = UPY_TAG_NUMBER;
        v->number = d;
    } else if (mp_obj_is_float(o)) {
        v->kind = UPY_TAG_NUMBER;
        v->number = mp_obj_get_float(o);
    } else {
        mp_raise_TypeError(MP_ERROR_TEXT("a tag takes a bool, an int or a float"));
    }
}

static int32_t plc_find(mp_obj_t name) {
    size_t len;
    const char *s = mp_obj_str_get_data(name, &len);
    if (len == 0 || len > UPY_TAG_NAME_MAX || memchr(s, 0, len) != NULL) {
        return -1;
    }
    char buf[UPY_TAG_NAME_MAX + 1];
    memcpy(buf, s, len);
    buf[len] = 0;
    return upy_host_find(buf);
}

static mp_obj_t plc_get_handle(int32_t handle) {
    upy_tag_value_t v;
    if (!upy_host_read(handle, &v)) {
        return mp_const_none;
    }
    return plc_value_to_obj(&v);
}

static mp_obj_t plc_set_handle(int32_t handle, mp_obj_t name, mp_obj_t value) {
    upy_tag_value_t v;
    plc_obj_to_value(value, &v);
    return mp_obj_new_bool(upy_host_write(handle, mp_obj_str_get_str(name), &v));
}

// --- Tag ---------------------------------------------------------------

static mp_obj_t plc_tag_make_new(const mp_obj_type_t *type, size_t n_args, size_t n_kw, const mp_obj_t *args) {
    mp_arg_check_num(n_args, n_kw, 1, 1, false);
    int32_t h = plc_find(args[0]);
    if (h < 0) {
        mp_raise_msg_varg(&mp_type_ValueError, MP_ERROR_TEXT("no tag '%s'"), mp_obj_str_get_str(args[0]));
    }
    plc_tag_obj_t *self = mp_obj_malloc(plc_tag_obj_t, type);
    self->handle = h;
    self->name = args[0];
    return MP_OBJ_FROM_PTR(self);
}

static void plc_tag_print(const mp_print_t *print, mp_obj_t self_in, mp_print_kind_t kind) {
    (void)kind;
    plc_tag_obj_t *self = MP_OBJ_TO_PTR(self_in);
    mp_printf(print, "Tag('%s')", mp_obj_str_get_str(self->name));
}

static mp_obj_t plc_tag_get(mp_obj_t self_in) {
    plc_tag_obj_t *self = MP_OBJ_TO_PTR(self_in);
    return plc_get_handle(self->handle);
}
static MP_DEFINE_CONST_FUN_OBJ_1(plc_tag_get_obj, plc_tag_get);

static mp_obj_t plc_tag_set(mp_obj_t self_in, mp_obj_t value) {
    plc_tag_obj_t *self = MP_OBJ_TO_PTR(self_in);
    return plc_set_handle(self->handle, self->name, value);
}
static MP_DEFINE_CONST_FUN_OBJ_2(plc_tag_set_obj, plc_tag_set);

static mp_obj_t plc_tag_name(mp_obj_t self_in) {
    plc_tag_obj_t *self = MP_OBJ_TO_PTR(self_in);
    return self->name;
}
static MP_DEFINE_CONST_FUN_OBJ_1(plc_tag_name_obj, plc_tag_name);

static const mp_rom_map_elem_t plc_tag_locals_table[] = {
    { MP_ROM_QSTR(MP_QSTR_get), MP_ROM_PTR(&plc_tag_get_obj) },
    { MP_ROM_QSTR(MP_QSTR_set), MP_ROM_PTR(&plc_tag_set_obj) },
    { MP_ROM_QSTR(MP_QSTR_name), MP_ROM_PTR(&plc_tag_name_obj) },
};
static MP_DEFINE_CONST_DICT(plc_tag_locals, plc_tag_locals_table);

MP_DEFINE_CONST_OBJ_TYPE(
    plc_type_tag,
    MP_QSTR_Tag,
    MP_TYPE_FLAG_NONE,
    make_new, plc_tag_make_new,
    print, plc_tag_print,
    locals_dict, &plc_tag_locals
    );

// --- module functions --------------------------------------------------

static mp_obj_t plc_read(mp_obj_t name) {
    int32_t h = plc_find(name);
    return h < 0 ? mp_const_none : plc_get_handle(h);
}
static MP_DEFINE_CONST_FUN_OBJ_1(plc_read_obj, plc_read);

static mp_obj_t plc_write(mp_obj_t name, mp_obj_t value) {
    int32_t h = plc_find(name);
    if (h < 0) {
        return mp_const_false;
    }
    return plc_set_handle(h, name, value);
}
static MP_DEFINE_CONST_FUN_OBJ_2(plc_write_obj, plc_write);

static mp_obj_t plc_cycle(void) {
    upy_host_cycle();
    mp_handle_pending(true);
    return mp_const_none;
}
static MP_DEFINE_CONST_FUN_OBJ_0(plc_cycle_obj, plc_cycle);

static mp_obj_t plc_sleep_ms(mp_obj_t ms_in) {
    mp_int_t ms = mp_obj_get_int(ms_in);
    if (ms < 0) {
        mp_raise_ValueError(MP_ERROR_TEXT("negative sleep"));
    }
    upy_host_sleep_ms((uint32_t)ms);
    mp_handle_pending(true);
    return mp_const_none;
}
static MP_DEFINE_CONST_FUN_OBJ_1(plc_sleep_ms_obj, plc_sleep_ms);

// ticks as MicroPython's time.ticks_ms(): 30 bits, so always a small int;
// differences through ticks_diff().
#define PLC_TICKS_MASK (0x3FFFFFFFu)

static mp_obj_t plc_ticks_ms(void) {
    return MP_OBJ_NEW_SMALL_INT(upy_host_now_ms() & PLC_TICKS_MASK);
}
static MP_DEFINE_CONST_FUN_OBJ_0(plc_ticks_ms_obj, plc_ticks_ms);

static mp_obj_t plc_ticks_diff(mp_obj_t end_in, mp_obj_t start_in) {
    mp_uint_t d = ((mp_uint_t)mp_obj_get_int_truncated(end_in) - (mp_uint_t)mp_obj_get_int_truncated(start_in)) & PLC_TICKS_MASK;
    mp_int_t s = (d & 0x20000000u) ? (mp_int_t)d - 0x40000000 : (mp_int_t)d;
    return MP_OBJ_NEW_SMALL_INT(s);
}
static MP_DEFINE_CONST_FUN_OBJ_2(plc_ticks_diff_obj, plc_ticks_diff);

static const mp_rom_map_elem_t plc_module_globals_table[] = {
    { MP_ROM_QSTR(MP_QSTR___name__), MP_ROM_QSTR(MP_QSTR_plc) },
    { MP_ROM_QSTR(MP_QSTR_Tag), MP_ROM_PTR(&plc_type_tag) },
    { MP_ROM_QSTR(MP_QSTR_read), MP_ROM_PTR(&plc_read_obj) },
    { MP_ROM_QSTR(MP_QSTR_write), MP_ROM_PTR(&plc_write_obj) },
    { MP_ROM_QSTR(MP_QSTR_cycle), MP_ROM_PTR(&plc_cycle_obj) },
    { MP_ROM_QSTR(MP_QSTR_sleep_ms), MP_ROM_PTR(&plc_sleep_ms_obj) },
    { MP_ROM_QSTR(MP_QSTR_ticks_ms), MP_ROM_PTR(&plc_ticks_ms_obj) },
    { MP_ROM_QSTR(MP_QSTR_ticks_diff), MP_ROM_PTR(&plc_ticks_diff_obj) },
};
static MP_DEFINE_CONST_DICT(plc_module_globals, plc_module_globals_table);

const mp_obj_module_t plc_user_cmodule = {
    .base = { &mp_type_module },
    .globals = (mp_obj_dict_t *)&plc_module_globals,
};

MP_REGISTER_MODULE(MP_QSTR_plc, plc_user_cmodule);
