// The `barcode` module: the codes a vision node reads, handed to a user
// program that decides which to send on.
//
//   import barcode, re
//   wanted = re.compile(r"^\d{13}$")        # {m,n} works (upy_re_expand.h)
//   while True:
//       code = barcode.next()               # waits for the next code
//       if wanted.match(code.text):
//           barcode.accept(code, "carton")  # sent on, labelled
//
// next(timeout_ms) gives None when nothing came in time; next() waits until
// a code comes (a stop still ends the program). A code has text, format
// ("EAN-13", "QRCode"...), seq, trigger (0 in continuous mode), t_ms,
// utc_ms (0 when the node has no clock) and truncated. accept(code[,
// label]) sends it on (label: up to 32 characters, the program's name for
// what it matched) and returns False when it couldn't (an old code, one sent
// already, the way out full). A code not accepted goes no further.
//
// C, as modplc.c: MicroPython raises by longjmp, never across C++. The host
// (upy_host.h, MpRunner.cpp) returns status codes.

#include <string.h>
#include "py/runtime.h"
#include "py/obj.h"
#include "upy_host.h"

typedef struct _barcode_code_obj_t {
    mp_obj_base_t base;
    uint32_t token;
    mp_obj_t text;
    mp_obj_t format;
    mp_obj_t seq;
    mp_obj_t trigger;
    mp_obj_t t_ms;
    mp_obj_t utc_ms;
    bool truncated;
} barcode_code_obj_t;

static void barcode_code_print(const mp_print_t *print, mp_obj_t self_in, mp_print_kind_t kind) {
    (void)kind;
    barcode_code_obj_t *self = MP_OBJ_TO_PTR(self_in);
    mp_print_str(print, "Code(format=");
    mp_obj_print_helper(print, self->format, PRINT_REPR);
    mp_print_str(print, ", text=");
    mp_obj_print_helper(print, self->text, PRINT_REPR);
    mp_print_str(print, ")");
}

static void barcode_code_attr(mp_obj_t self_in, qstr attr, mp_obj_t *dest) {
    if (dest[0] != MP_OBJ_NULL) {
        return;   // read only: store/delete fail
    }
    barcode_code_obj_t *self = MP_OBJ_TO_PTR(self_in);
    switch (attr) {
        case MP_QSTR_text: dest[0] = self->text; break;
        case MP_QSTR_format: dest[0] = self->format; break;
        case MP_QSTR_seq: dest[0] = self->seq; break;
        case MP_QSTR_trigger: dest[0] = self->trigger; break;
        case MP_QSTR_t_ms: dest[0] = self->t_ms; break;
        case MP_QSTR_utc_ms: dest[0] = self->utc_ms; break;
        case MP_QSTR_truncated: dest[0] = mp_obj_new_bool(self->truncated); break;
        default: break;
    }
}

static MP_DEFINE_CONST_OBJ_TYPE(
    barcode_type_code,
    MP_QSTR_Code,
    MP_TYPE_FLAG_NONE,
    print, barcode_code_print,
    attr, barcode_code_attr
    );

static mp_obj_t barcode_next(size_t n_args, const mp_obj_t *args) {
    bool forever = n_args == 0 || args[0] == mp_const_none;
    uint32_t timeout = 0;
    if (!forever) {
        mp_int_t t = mp_obj_get_int(args[0]);
        if (t < 0) {
            mp_raise_ValueError(MP_ERROR_TEXT("negative timeout"));
        }
        timeout = (uint32_t)t;
    }
    upy_code_t c;
    memset(&c, 0, sizeof c);
    int r = upy_host_code_next(timeout, forever, &c);
    // A stop asked while waiting ends the program here.
    mp_handle_pending(true);
    if (r < 0) {
        mp_raise_msg(&mp_type_RuntimeError, MP_ERROR_TEXT("no barcodes in this program's host"));
    }
    if (r == 0) {
        return mp_const_none;
    }
    barcode_code_obj_t *o = mp_obj_malloc(barcode_code_obj_t, &barcode_type_code);
    o->token = c.token;
    o->text = mp_obj_new_str(c.text, c.len);
    o->format = mp_obj_new_str(c.format, strlen(c.format));
    o->seq = mp_obj_new_int_from_uint(c.seq);
    o->trigger = mp_obj_new_int_from_uint(c.trigger);
    o->t_ms = mp_obj_new_int_from_uint(c.t_ms);
    o->utc_ms = mp_obj_new_int_from_ull(c.utc_ms);
    o->truncated = c.truncated;
    return MP_OBJ_FROM_PTR(o);
}
static MP_DEFINE_CONST_FUN_OBJ_VAR_BETWEEN(barcode_next_obj, 0, 1, barcode_next);

static mp_obj_t barcode_accept(size_t n_args, const mp_obj_t *args) {
    if (!mp_obj_is_type(args[0], &barcode_type_code)) {
        mp_raise_TypeError(MP_ERROR_TEXT("accept() takes a Code from barcode.next()"));
    }
    barcode_code_obj_t *code = MP_OBJ_TO_PTR(args[0]);
    const char *label = "";
    size_t len = 0;
    if (n_args > 1 && args[1] != mp_const_none) {
        label = mp_obj_str_get_data(args[1], &len);
        if (len > UPY_CODE_LABEL_MAX) {
            mp_raise_ValueError(MP_ERROR_TEXT("label longer than 32"));
        }
        for (size_t i = 0; i < len; i++) {
            unsigned char ch = (unsigned char)label[i];
            if (ch < 0x20 || ch == 0x7F) {
                mp_raise_ValueError(MP_ERROR_TEXT("control character in label"));
            }
        }
    }
    return mp_obj_new_bool(upy_host_code_accept(code->token, label, len));
}
static MP_DEFINE_CONST_FUN_OBJ_VAR_BETWEEN(barcode_accept_obj, 1, 2, barcode_accept);

static const mp_rom_map_elem_t barcode_module_globals_table[] = {
    { MP_ROM_QSTR(MP_QSTR___name__), MP_ROM_QSTR(MP_QSTR_barcode) },
    { MP_ROM_QSTR(MP_QSTR_Code), MP_ROM_PTR(&barcode_type_code) },
    { MP_ROM_QSTR(MP_QSTR_next), MP_ROM_PTR(&barcode_next_obj) },
    { MP_ROM_QSTR(MP_QSTR_accept), MP_ROM_PTR(&barcode_accept_obj) },
};
static MP_DEFINE_CONST_DICT(barcode_module_globals, barcode_module_globals_table);

const mp_obj_module_t barcode_user_cmodule = {
    .base = { &mp_type_module },
    .globals = (mp_obj_dict_t *)&barcode_module_globals,
};

MP_REGISTER_MODULE(MP_QSTR_barcode, barcode_user_cmodule);
