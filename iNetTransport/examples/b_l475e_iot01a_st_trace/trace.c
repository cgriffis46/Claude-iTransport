/*
 * trace.c — every command ST's WiFi_HTTP_Server sends the ISM43362, and
 * every answer, written to USART1 (the ST-LINK's virtual COM port) with the
 * time, so our eswifi::Ism43362 can be compared with ST's own code on the
 * same board and module.
 *
 * Linked in with -Wl,--wrap (CMakeLists.txt), so ST's files stay as they
 * are:
 *   SPI_WIFI_SendData/ReceiveData  es_wifi_io.c's, as wifi.c registers them
 *   __io_putchar                   printf's characters (ST's main.c sends
 *                                  them with a blocking HAL_UART_Transmit;
 *                                  here they share the trace's ring)
 *   WIFI_Connect                   main.c's SSID and PASSWORD are ST's
 *                                  placeholders: the network comes from here
 *
 * Lines:
 *   <s.ms> > <command>                    (+N B of data for S3)
 *   <s.ms> < <answer> [ms, N B]           ms: in ReceiveData, which first
 *                                         waits for READY to rise (the
 *                                         module's time to answer)
 *   <s.ms> ! <what> failed (rc)           SendData/ReceiveData < 0
 * CR LF in an answer shows as "|", other unprintable bytes as ".".
 *
 * Never written: C2's passphrase ("C2=(hidden)") and C?'s answer, which
 * holds it. R0 answers and S3 data: their first TRACE_DATA_BYTES bytes
 * (the browser's requests and the page: nothing secret on this server).
 *
 * The ring is written only from the main loop (ST's code is one loop, no
 * RTOS) and emptied by the USART1 interrupt, one byte per TXE, so tracing
 * costs microseconds, not the 9 ms a line takes at 115200. A full ring drops
 * whole lines and says how many at the next one that fits.
 */
#include "main.h"
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#if defined(WIFI_SECRETS_FILE) && !defined(WIFI_SSID)
#include WIFI_SECRETS_FILE
#endif
#ifndef WIFI_SSID
#error "no network: WIFI_SSID/WIFI_PASS (see CMakeLists.txt)"
#endif
#ifndef TRACE_DATA_BYTES
#define TRACE_DATA_BYTES 48
#endif

/* --- the ring, emptied by the USART1 interrupt ------------------------------ */
#define RING_BYTES 8192u   /* a power of two */
/* In SRAM2: ST's linker script keeps all but ~0.9 KB of SRAM1 for its heap
 * and stack. Its .sram2 has a load image in flash (8 KB of zeros: harmless),
 * and every byte is written before it is read, copied or not. */
static char ring[RING_BYTES] __attribute__((section(".sram2")));
static volatile uint32_t ringHead, ringTail;   /* head: main loop; tail: interrupt */
static uint32_t droppedLines;
static int irqOn;

void USART1_IRQHandler(void)
{
  if ((USART1->CR1 & USART_CR1_TXEIE) && (USART1->ISR & USART_ISR_TXE)) {
    if (ringTail != ringHead) {
      USART1->TDR = (uint8_t)ring[ringTail & (RING_BYTES - 1)];
      ringTail = ringTail + 1;
    } else {
      USART1->CR1 &= ~USART_CR1_TXEIE;
    }
  }
}

static void kick(void)
{
  if (!irqOn) {   /* the UART itself is ST's (BSP_COM_Init in main.c) */
    HAL_NVIC_SetPriority(USART1_IRQn, 15, 0);
    HAL_NVIC_EnableIRQ(USART1_IRQn);
    irqOn = 1;
  }
  __disable_irq();   /* the interrupt also writes CR1 */
  USART1->CR1 |= USART_CR1_TXEIE;
  __enable_irq();
}

/* All of a line or none of it. */
static void putLine(const char *s, uint32_t n)
{
  if (RING_BYTES - (ringHead - ringTail) < n) {
    ++droppedLines;
    return;
  }
  for (uint32_t i = 0; i < n; ++i) ring[(ringHead + i) & (RING_BYTES - 1)] = s[i];
  ringHead = ringHead + n;
  kick();
}

static void tracef(const char *fmt, ...)
{
  char line[300];
  int n = 0;
  if (droppedLines) {
    n = snprintf(line, sizeof line, "[trace: %lu lines dropped]\r\n", (unsigned long)droppedLines);
    if (RING_BYTES - (ringHead - ringTail) >= (uint32_t)n) {
      droppedLines = 0;
      putLine(line, (uint32_t)n);
    }
  }
  const uint32_t t = HAL_GetTick();
  n = snprintf(line, sizeof line, "%5lu.%03lu ", (unsigned long)(t / 1000), (unsigned long)(t % 1000));
  va_list ap;
  va_start(ap, fmt);
  int m = vsnprintf(line + n, sizeof line - (size_t)n - 2, fmt, ap);
  va_end(ap);
  if (m < 0) m = 0;
  n += m;
  if (n > (int)sizeof line - 2) n = (int)sizeof line - 2;
  line[n++] = '\r';
  line[n++] = '\n';
  putLine(line, (uint32_t)n);
}

/* printf: ST's own log lines, through the same ring ("\n" made "\r\n"). */
int __wrap___io_putchar(int ch)
{
  if (ch == '\n') {
    char crlf[2] = {'\r', '\n'};
    putLine(crlf, 2);
  } else {
    char c = (char)ch;
    putLine(&c, 1);
  }
  return ch;
}

/* --- the module's commands and answers ---------------------------------------- */
int16_t __real_SPI_WIFI_SendData(const uint8_t *pdata, uint16_t len, uint32_t timeout);
int16_t __real_SPI_WIFI_ReceiveData(uint8_t *pData, uint16_t len, uint32_t timeout);

static char lastCmd[4];   /* the last command's name, for its answer */

/* Printable text: CR LF as "|", the rest of the unprintable as ".". */
static size_t show(char *out, size_t cap, const uint8_t *p, size_t n)
{
  size_t o = 0;
  for (size_t i = 0; i < n && o + 1 < cap; ++i) {
    const uint8_t c = p[i];
    if (c == '\r' && i + 1 < n && p[i + 1] == '\n') { out[o++] = '|'; ++i; }
    else if (c == '\r' || c == '\n') out[o++] = '|';
    else out[o++] = (c >= 0x20 && c < 0x7F) ? (char)c : '.';
  }
  out[o] = 0;
  return o;
}

int16_t __wrap_SPI_WIFI_SendData(const uint8_t *pdata, uint16_t len, uint32_t timeout)
{
  const uint32_t t0 = HAL_GetTick();
  const int16_t rc = __real_SPI_WIFI_SendData(pdata, len, timeout);
  const uint32_t ms = HAL_GetTick() - t0;

  size_t cmdLen = 0;   /* up to the "\r" */
  while (cmdLen < len && pdata[cmdLen] != '\r') ++cmdLen;
  memset(lastCmd, 0, sizeof lastCmd);
  memcpy(lastCmd, pdata, cmdLen < 2 ? cmdLen : 2);

  char text[200];
  if (cmdLen >= 3 && memcmp(pdata, "C2=", 3) == 0) {
    strcpy(text, "C2=(hidden)");
  } else {
    show(text, sizeof text, pdata, cmdLen > 120 ? 120 : cmdLen);
  }
  const size_t data = cmdLen < len ? len - cmdLen - 1 : 0;   /* after the "\r" */
  if (memcmp(lastCmd, "S3", 2) == 0 && data > 0) {
    char d[TRACE_DATA_BYTES + 1];
    show(d, sizeof d, pdata + cmdLen + 1, data < TRACE_DATA_BYTES ? data : TRACE_DATA_BYTES);
    tracef("> %s +%u B \"%s\"%s%s", text, (unsigned)data, d, data > TRACE_DATA_BYTES ? "..." : "",
           ms > 1 ? " (waited for READY)" : "");
  } else {
    tracef("> %s%s", text, ms > 1 ? " (waited for READY)" : "");
  }
  if (rc < 0) tracef("! send failed (%d) after %lu ms", rc, (unsigned long)ms);
  return rc;
}

int16_t __wrap_SPI_WIFI_ReceiveData(uint8_t *pData, uint16_t len, uint32_t timeout)
{
  const uint32_t t0 = HAL_GetTick();
  const int16_t rc = __real_SPI_WIFI_ReceiveData(pData, len, timeout);
  const uint32_t ms = HAL_GetTick() - t0;
  if (rc < 0) {
    tracef("! answer to %s failed (%d) after %lu ms", lastCmd, rc, (unsigned long)ms);
    return rc;
  }
  size_t n = (size_t)rc;
  while (n > 0 && pData[n - 1] == 0x15) --n;   /* the module's padding */
  char text[220];
  if (memcmp(lastCmd, "C?", 2) == 0) {
    strcpy(text, "(C?'s answer hidden: it holds the passphrase)");
  } else if (memcmp(lastCmd, "R0", 2) == 0 && n > TRACE_DATA_BYTES + 8) {
    const size_t k = show(text, sizeof text - 4, pData, TRACE_DATA_BYTES);
    strcpy(text + k, "...");
  } else {
    show(text, sizeof text, pData, n > 200 ? 200 : n);
  }
  tracef("< %s [%lu ms, %u B]", text, (unsigned long)ms, (unsigned)rc);
  return rc;
}

/* --- the network: ours, not main.c's placeholders ------------------------------ */
WIFI_Status_t __real_WIFI_Connect(const char *SSID, const char *Password, WIFI_Ecn_t ecn);

WIFI_Status_t __wrap_WIFI_Connect(const char *SSID, const char *Password, WIFI_Ecn_t ecn)
{
  (void)SSID;
  (void)Password;
  tracef("[trace] joining \"%s\" (main.c's \"Connecting to\" line shows ST's placeholders)", WIFI_SSID);
  return __real_WIFI_Connect(WIFI_SSID, WIFI_PASS, WIFI_PASS[0] ? ecn : WIFI_ECN_OPEN);
}
