/*
 * log.h — timestamped lines on the ST-LINK virtual COM port (USART1,
 * 115200 8N1). Thread-safe once the kernel runs; never from an ISR.
 */
#ifndef BRINGUP_LOG_H
#define BRINGUP_LOG_H

#ifdef __cplusplus
extern "C" {
#endif

void log_init(void);
void log_printf(const char *fmt, ...) __attribute__((format(printf, 1, 2)));

/* Fatal: prints straight to the UART registers (works with interrupts
 * off, from a fault handler), then blinks LED2 fast for ever. */
void panic(const char *msg) __attribute__((noreturn));

#ifdef __cplusplus
}
#endif

/* A float as text with decimals ("--" for NAN): newlib-nano's printf has
 * no %f. buf holds 24 bytes; returns buf. */
#ifdef __cplusplus
const char *log_num(float v, unsigned decimals, char *buf);
#endif

#endif /* BRINGUP_LOG_H */
