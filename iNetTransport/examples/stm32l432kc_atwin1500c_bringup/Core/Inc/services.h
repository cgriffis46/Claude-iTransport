/*
 * services.h — the classic test services, on any xNetInterface, for the
 * PC-side bring-up script (iNetTransport/tools/net_bringup.py):
 *
 *   echo     port 7   everything received is sent back      (RFC 862)
 *   discard  port 9   everything received is counted, dropped (RFC 863)
 *   chargen  port 19  sends a known pattern until the peer closes (RFC 864)
 *   time     port 37  the board's clock: 32-bit seconds since 1900   (RFC 868)
 *                     (nothing, if the time isn't set yet)
 *
 * Each service has a thread that listens; every connection it accepts gets
 * a thread of its own (1 KB of stack from the FreeRTOS heap while it
 * lasts), up to the service's number of clients at once.
 */
#ifndef BRINGUP_SERVICES_H
#define BRINGUP_SERVICES_H

#include <stdint.h>
#include <atomic>
#include "xNetInterface.h"

// Updated by every client thread, read by the statistics line: atomic
// (lock-free on a Cortex-M3/M4/M7).
struct ServiceStats {
	std::atomic<uint32_t> connections;
	std::atomic<uint32_t> bytesIn;
	std::atomic<uint32_t> bytesOut;
	// Stack high-water marks, in bytes used of SERVICE_CLIENT_STACK and
	// SERVICE_LISTENER_STACK: the most any client thread used (measured as
	// it ends), and the most a listening thread has used so far (measured
	// at each connection). From FreeRTOS's fill pattern
	// (osThreadGetStackSpace), so a lower bound: a frame that skipped
	// bytes without writing them isn't seen.
	std::atomic<uint32_t> clientStackPeak;
	std::atomic<uint32_t> listenerStackPeak;
};

// Each thread's stack, bytes: a client's comes from the FreeRTOS heap for
// as long as its connection lasts, a listener's for good.
const uint32_t SERVICE_CLIENT_STACK = 1024;
const uint32_t SERVICE_LISTENER_STACK = 1024;

enum : uint8_t { SERVICE_ECHO = 1, SERVICE_DISCARD = 2, SERVICE_CHARGEN = 4, SERVICE_TIME = 8, SERVICE_ALL = 15 };

// Starts a thread on net for each service in mask. tag names them in
// the log. An ESP-AT module listens on one port only: give it
// SERVICE_ECHO alone. clients: connections each service serves at once,
// each holding one of the interface's sockets; four client slots in all
// (kPoolSlots in services.cpp), shared by every service started.
void services_start(xNetInterface &net, const char *tag, ServiceStats &stats, uint8_t mask, uint8_t clients = 1);

// True when no idle client slot's buffer holds a past client's bytes
// (each is wiped as its client ends). For tests and diagnostics.
bool services_idle_buffers_clear();

// The chargen stream: line k (0-based) is 72 printable characters
// starting at ' ' + (k % 95), wrapping within ' '..'~', then "\r\n".
// The script regenerates it to check every byte.
uint8_t chargen_byte(uint32_t offset);

#endif /* BRINGUP_SERVICES_H */
