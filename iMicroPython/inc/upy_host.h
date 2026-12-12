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
// print() and tracebacks.
void upy_host_print(const char* s, size_t len);
// MicroPython has hit something it can't recover from (nlr_jump_fail):
// never returns.
void upy_host_fatal(const char* what);

#ifdef __cplusplus
}
#endif
