// What MicroPython's side (modplc.c, upy_port.c) calls on our side
// (MpRunner.cpp). Plain C; none of these raise: they return status.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define UPY_TAG_NAME_MAX 63

enum { UPY_TAG_NONE = 0, UPY_TAG_BOOL = 1, UPY_TAG_NUMBER = 2 };

typedef struct {
    int kind;
    bool b;
    double number;
} upy_tag_value_t;

// -1 if there is no such tag.
int32_t upy_host_find(const char* name);
// false: the value can't be had now.
bool upy_host_read(int32_t handle, upy_tag_value_t* out);
// false: refused. name is for the audit.
bool upy_host_write(int32_t handle, const char* name, const upy_tag_value_t* value);

uint32_t upy_host_now_ms(void);
// Sleeps; back early only when a stop is requested.
void upy_host_sleep_ms(uint32_t ms);
// The end of the program's pass (plc.cycle()).
void upy_host_cycle(void);
// --- the barcode module (modules/barcode) ---
#define UPY_CODE_LABEL_MAX 32

typedef struct {
    uint32_t token;        // what accept() names it by
    uint32_t seq;          // the node's event number
    uint32_t trigger;      // the trigger's number; 0 in continuous mode
    uint32_t t_ms;         // when it was seen (the node's ms clock)
    uint64_t utc_ms;       // the same in Unix ms; 0 when not known
    const char *format;    // "EAN-13", "QRCode"...
    const char *text;      // len bytes, not NUL-ended
    size_t len;
    bool truncated;        // the symbol held more than the node keeps
} upy_code_t;

// The next code, waiting up to timeout_ms (forever when forever is set) or
// until a stop is asked. 1: out filled, its strings valid until the next
// call; 0: none (timeout or stop); -1: this program has no codes.
int upy_host_code_next(uint32_t timeout_ms, bool forever, upy_code_t *out);
// Sends the code on (to the cloud, the PLC), named by the program with
// label (label_len bytes, may be 0). false: not sent (a code too old, one
// already sent, the way out full, no codes).
bool upy_host_code_accept(uint32_t token, const char *label, size_t label_len);

// print() and tracebacks.
void upy_host_print(const char* s, size_t len);
// MicroPython has hit something it can't recover from (nlr_jump_fail):
// never returns.
void upy_host_fatal(const char* what);

#ifdef __cplusplus
}
#endif
