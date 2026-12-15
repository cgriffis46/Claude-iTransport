// Our side of MicroPython's embed port, in place of the generated package's
// port/embed_util.c and port/mphalport.c (not compiled): those print through
// printf and spin for ever on a fatal error. Here print goes to the host and
// a fatal error is the host's (upy_host_fatal: log, then the watchdog).
//
// upy_vm_run() is the whole life of one program: the VM set up on the given
// heap, the .mpy loaded and run, the VM torn down. Only this file and
// modplc.c touch MicroPython: its exceptions are longjmps (nlr) and must not
// cross a C++ frame.

#include <string.h>
#include "py/gc.h"
#include "py/mphal.h"
#include "py/nlr.h"
#include "py/persistentcode.h"
#include "py/reader.h"
#include "py/runtime.h"
#include "py/stackctrl.h"
#include "shared/runtime/gchelper.h"
#include "upy_host.h"
#include "upy_vm.h"

void mp_hal_stdout_tx_strn_cooked(const char *str, size_t len) {
    upy_host_print(str, len);
}

#if MICROPY_ENABLE_GC
void gc_collect(void) {
    gc_collect_start();
    gc_helper_collect_regs_and_stack();
    gc_collect_end();
}
#endif

void nlr_jump_fail(void *val) {
    (void)val;
    upy_host_fatal("MicroPython: an exception with no handler (nlr_jump_fail)");
    for (;;) {
        // upy_host_fatal never returns; this only satisfies NORETURN.
    }
}

static void err_strn(void *env, const char *str, size_t len) {
    const upy_vm_print_t *p = (const upy_vm_print_t *)env;
    if (p != NULL && p->fn != NULL) {
        p->fn(p->ctx, str, len);
    }
}

// The program's bytes for the loader, from a source a piece at a time.
// MicroPython's own memory reader answers MP_READER_EOF (0xFFFF) past the
// end, whose low byte has the "more follows" bit set: read_uint() then loops
// for ever on a cut-short file (found by upy_test). This one raises instead,
// inside the load's handler; so does a store that fails.
typedef struct {
    const upy_vm_source_t *source;
    uint8_t buf[64];
    size_t at;
    size_t len;
} upy_src_reader_t;

static mp_uint_t src_readbyte(void *data) {
    upy_src_reader_t *r = (upy_src_reader_t *)data;
    if (r->at >= r->len) {
        int n = r->source->read(r->source->ctx, r->buf, sizeof r->buf);
        if (n < 0) {
            mp_raise_msg(&mp_type_OSError, MP_ERROR_TEXT("can't read the program from the store"));
        }
        if (n == 0) {
            mp_raise_ValueError(MP_ERROR_TEXT("the program is cut short"));
        }
        r->at = 0;
        r->len = (size_t)n > sizeof r->buf ? sizeof r->buf : (size_t)n;
    }
    return r->buf[r->at++];
}

static void src_close(void *data) {
    (void)data;
}

// The source for a program in memory.
typedef struct {
    const uint8_t *at;
    const uint8_t *end;
} upy_mem_t;

static int mem_read(void *ctx, uint8_t *buf, size_t cap) {
    upy_mem_t *m = (upy_mem_t *)ctx;
    size_t n = (size_t)(m->end - m->at);
    if (n > cap) {
        n = cap;
    }
    memcpy(buf, m->at, n);
    m->at += n;
    return (int)n;
}

// A traceback printed outside every handler would make an exception while
// printing (a full stack, a full heap) fatal: it gets a handler of its own.
static void print_exc(const mp_print_t *print, const char *before, mp_obj_t exc) {
    nlr_buf_t nlr;
    if (nlr_push(&nlr) == 0) {
        if (before != NULL) {
            mp_print_str(print, before);
        }
        mp_obj_print_exception(print, exc);
        nlr_pop();
    } else {
        mp_print_str(print, "(an exception while printing the exception)\n");
    }
}

static bool is_type(mp_obj_t exc, const mp_obj_type_t *type) {
    return mp_obj_is_subclass_fast(MP_OBJ_FROM_PTR(mp_obj_get_type(exc)), MP_OBJ_FROM_PTR(type));
}

upy_vm_result_t upy_vm_run(void *heap, size_t heap_bytes,
    void *stack_top, size_t stack_limit,
    const uint8_t *mpy, size_t len,
    const upy_vm_print_t *errors,
    upy_vm_mem_t *mem) {
    upy_mem_t m = { mpy, mpy + len };
    upy_vm_source_t src = { &m, mem_read };
    return upy_vm_run_source(heap, heap_bytes, stack_top, stack_limit, &src, errors, mem);
}

upy_vm_result_t upy_vm_run_source(void *heap, size_t heap_bytes,
    void *stack_top, size_t stack_limit,
    const upy_vm_source_t *source,
    const upy_vm_print_t *errors,
    upy_vm_mem_t *mem) {
    mp_print_t err_print = { (void *)errors, err_strn };
    upy_vm_result_t result = UPY_VM_DONE;

    mp_stack_set_top(stack_top);
    mp_stack_set_limit(stack_limit);
    gc_init(heap, (uint8_t *)heap + heap_bytes);
    mp_init();   // leaves vm_abort alone: upy_vm_clear_abort() is the caller's

    // Load: a file that isn't a .mpy this VM can run is BadProgram, before
    // anything of it runs.
    mp_obj_t fun = MP_OBJ_NULL;
    nlr_buf_t nlr;
    if (nlr_push(&nlr) == 0) {
        mp_module_context_t *ctx = m_new_obj(mp_module_context_t);
        ctx->module.globals = mp_globals_get();
        mp_compiled_module_t cm;
        cm.context = ctx;
        upy_src_reader_t sr;
        sr.source = source;
        sr.at = 0;
        sr.len = 0;
        mp_reader_t reader = { &sr, src_readbyte, src_close };
        mp_raw_code_load(&reader, &cm);
        fun = mp_make_function_from_proto_fun(cm.rc, ctx, MP_OBJ_NULL);
        nlr_pop();
    } else {
        print_exc(&err_print, "can't load the program: ", MP_OBJ_FROM_PTR(nlr.ret_val));
        result = UPY_VM_BAD_PROGRAM;
    }

    if (fun != MP_OBJ_NULL) {
        // Run. upy_vm_abort() jumps straight here (ret_val NULL), past
        // every try/except of the program.
        nlr_set_abort(&nlr);
        if (nlr_push(&nlr) == 0) {
            mp_call_function_0(fun);
            nlr_pop();
        } else if (nlr.ret_val == NULL) {
            result = UPY_VM_STOPPED;
        } else {
            mp_obj_t exc = MP_OBJ_FROM_PTR(nlr.ret_val);
            if (is_type(exc, &mp_type_SystemExit)) {
                result = UPY_VM_DONE;
            } else {
                result = is_type(exc, &mp_type_MemoryError) ? UPY_VM_NO_MEMORY : UPY_VM_ERROR;
                print_exc(&err_print, NULL, exc);
            }
        }
        nlr_set_abort(NULL);
    }

    if (mem != NULL) {
        gc_info_t info;
        gc_info(&info);
        mem->total = info.total;
        mem->used = info.used;
        mem->max_free_block = info.max_free * MICROPY_BYTES_PER_GC_BLOCK;
    }
    mp_deinit();
    return result;
}

void upy_vm_clear_abort(void) {
    MP_STATE_VM(vm_abort) = false;
}

void upy_vm_abort(void) {
    mp_sched_vm_abort();
}

void upy_vm_mem(upy_vm_mem_t *mem) {
    gc_info_t info;
    gc_info(&info);
    mem->total = info.total;
    mem->used = info.used;
    mem->max_free_block = info.max_free * MICROPY_BYTES_PER_GC_BLOCK;
}
