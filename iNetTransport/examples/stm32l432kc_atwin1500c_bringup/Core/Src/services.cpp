/*
 * services.cpp — echo, discard and chargen; see services.h.
 *
 * Each service has a thread that listens and accepts. Every connection it
 * accepts gets a thread of its own, created for it and ended when the
 * connection closes, as xHttpServer does. A service has a fixed number of
 * client slots (an xClient and a buffer each, from a pool made once at
 * start); while all of them are busy nothing listens on its port, and the
 * interface refuses new peers.
 */

#include <new>
#include <string.h>
#include "services.h"
#include "cmsis_os2.h"
#include "FreeRTOS.h"
#include "task.h"
#include "xClient.h"
#include "log.h"

namespace {

enum class Kind : uint8_t { Echo, Discard, Chargen, Time };

struct Service;

struct Client {
	Service      *sv;
	xClient      *sock;
	volatile bool busy;
	uint8_t       buf[256];
};

struct Service {
	xNetInterface  *net;
	const char     *tag;
	ServiceStats   *stats;
	Kind            kind;
	uint16_t        port;
	const char     *name;
	Client         *slot;		// clients of them, in the pool
	uint8_t         clients;
	osSemaphoreId_t free;		// slots not serving anyone
	std::atomic<uint8_t> active;	// client threads now
};

// The pool every service takes its client slots from.
const uint8_t kPoolSlots = 4;

// FreeRTOSConfig.h asks heap_4 to zero what is freed (a client thread's
// stack). Kernels before V10.5.0 ignore that (general knowledge).
#if defined(tskKERNEL_VERSION_MAJOR) && \
	(tskKERNEL_VERSION_MAJOR < 10 || (tskKERNEL_VERSION_MAJOR == 10 && tskKERNEL_VERSION_MINOR < 5))
#warning "FreeRTOS before V10.5.0: configHEAP_CLEAR_MEMORY_ON_FREE is ignored, ended client threads' stacks stay in the heap"
#endif
Client g_pool[kPoolSlots];
alignas(xClient) uint8_t g_sockStore[kPoolSlots][sizeof(xClient)];
uint8_t g_poolUsed = 0;

// Bytes of the calling thread's stack used so far, of size.
uint32_t stackUsed(uint32_t size) {
	const uint32_t left = osThreadGetStackSpace(osThreadGetId());
	return left < size ? size - left : 0;
}

void raisePeak(std::atomic<uint32_t> &peak, uint32_t v) {
	uint32_t was = peak.load();
	while (v > was && !peak.compare_exchange_weak(was, v)) {
	}
}

// One connection, on its client's thread. Returns the bytes moved.
uint32_t serveOne(Service &sv, xClient &client, uint8_t *buf) {
	uint32_t moved = 0;

	switch (sv.kind) {
	case Kind::Echo:
		for (;;) {
			const int32_t n = client.read(buf, 256, 30000);
			if (n <= 0) break;	// closed, or idle 30 s
			sv.stats->bytesIn += static_cast<uint32_t>(n);
			if (client.write(buf, static_cast<size_t>(n), 5000) != n) break;
			sv.stats->bytesOut += static_cast<uint32_t>(n);
			moved += n;
		}
		break;
	case Kind::Discard:
		for (;;) {
			const int32_t n = client.read(buf, 256, 30000);
			if (n <= 0) break;
			sv.stats->bytesIn += static_cast<uint32_t>(n);
			moved += n;
		}
		break;
	case Kind::Time: {
		const uint64_t ms = sv.net->unixTimeMs();
		if (ms == 0) break;	// not set yet: say nothing
		const uint32_t sec1900 = static_cast<uint32_t>(ms / 1000 + 2208988800ull);
		buf[0] = static_cast<uint8_t>(sec1900 >> 24);
		buf[1] = static_cast<uint8_t>(sec1900 >> 16);
		buf[2] = static_cast<uint8_t>(sec1900 >> 8);
		buf[3] = static_cast<uint8_t>(sec1900);
		if (client.write(buf, 4, 1000) == 4) {
			moved = 4;
			sv.stats->bytesOut += 4;
			client.flush(1000);
		}
		break;
	}
	case Kind::Chargen:
		for (uint32_t off = 0;;) {
			for (int i = 0; i < 256; ++i) buf[i] = chargen_byte(off + i);
			const int32_t n = client.write(buf, 256, 5000);
			if (n <= 0) break;	// the peer closed
			off += n;
			moved += n;
			sv.stats->bytesOut += static_cast<uint32_t>(n);
			if (n < 256) break;	// stuck for 5 s
		}
		break;
	}
	return moved;
}

void clientThread(void *arg) {
	Client &c = *static_cast<Client *>(arg);
	Service &sv = *c.sv;
	const uint32_t t0 = osKernelGetTickCount();
	const uint32_t moved = serveOne(sv, *c.sock, c.buf);
	c.sock->stop();
	log_printf("[%s] %s: closed, %lu bytes in %lu ms", sv.tag, sv.name,
	           static_cast<unsigned long>(moved), static_cast<unsigned long>(osKernelGetTickCount() - t0));
	// The deepest this thread went, log_printf() included; the line below
	// goes no deeper than the one above.
	const uint32_t used = stackUsed(SERVICE_CLIENT_STACK);
	raisePeak(sv.stats->clientStackPeak, used);
	log_printf("[%s] %s: stack %lu of %lu B used", sv.tag, sv.name,
	           static_cast<unsigned long>(used), static_cast<unsigned long>(SERVICE_CLIENT_STACK));
	memset(c.buf, 0, sizeof c.buf);	// the client's last bytes don't wait for the next
	sv.active--;
	c.busy = false;
	osSemaphoreRelease(sv.free);
	osThreadExit();
}

// The service's own thread: listens with a free slot, hands each
// connection to a new thread, and listens again.
void daemon(void *arg) {
	Service &sv = *static_cast<Service *>(arg);
	sv.net->waitAddress(xNetInterface::kForever);

	for (;;) {
		if (osSemaphoreAcquire(sv.free, osWaitForever) != osOK) continue;
		Client *c = nullptr;
		for (uint8_t i = 0; i < sv.clients && c == nullptr; ++i) {
			if (!sv.slot[i].busy) c = &sv.slot[i];
		}
		if (c == nullptr) {	// can't happen: the semaphore counts the free slots
			osSemaphoreRelease(sv.free);
			osDelay(100);
			continue;
		}
		if (!c->sock->listen(sv.port) || !c->sock->accept(xNetInterface::kForever)) {
			c->sock->stop();	// no socket free, or the network went away
			osSemaphoreRelease(sv.free);
			osDelay(1000);
			continue;
		}
		c->busy = true;
		const unsigned now = ++sv.active;
		sv.stats->connections++;
		raisePeak(sv.stats->listenerStackPeak, stackUsed(SERVICE_LISTENER_STACK));
		log_printf("[%s] %s: connection (%u of %u)", sv.tag, sv.name, now, sv.clients);
		osThreadAttr_t a = {};
		a.name = sv.name;
		a.stack_size = SERVICE_CLIENT_STACK;
		a.priority = osPriorityNormal;
		if (osThreadNew(clientThread, c, &a) == nullptr) {
			log_printf("[%s] %s: no thread for it (FreeRTOS heap): closed", sv.tag, sv.name);
			c->sock->stop();
			sv.active--;
			c->busy = false;
			osSemaphoreRelease(sv.free);
		}
	}
}

} // namespace

bool services_idle_buffers_clear() {
	for (uint8_t i = 0; i < g_poolUsed; ++i) {
		if (g_pool[i].busy) continue;
		for (size_t k = 0; k < sizeof g_pool[i].buf; ++k) if (g_pool[i].buf[k] != 0) return false;
	}
	return true;
}

uint8_t chargen_byte(uint32_t offset) {
	const uint32_t line = offset / 74, col = offset % 74;
	if (col == 72) return '\r';
	if (col == 73) return '\n';
	return static_cast<uint8_t>(' ' + (line + col) % 95);
}

void services_start(xNetInterface &net, const char *tag, ServiceStats &stats, uint8_t mask, uint8_t clients) {
	static Service sv[2][4];	// two interfaces at most
	static int used = 0;
	if (used >= 2) return;
	Service *s = sv[used++];
	const Kind kinds[4] = {Kind::Echo, Kind::Discard, Kind::Chargen, Kind::Time};
	const uint16_t ports[4] = {7, 9, 19, 37};
	const char *names[4] = {"echo", "discard", "chargen", "time"};
	for (int i = 0; i < 4; ++i) {
		if (!(mask & (1u << i))) continue;
		uint8_t n = clients < 1 ? 1 : clients;
		if (n > kPoolSlots - g_poolUsed) n = static_cast<uint8_t>(kPoolSlots - g_poolUsed);
		if (n == 0) {
			log_printf("[%s] %s: not started, no client slot left (kPoolSlots in services.cpp)", tag, names[i]);
			continue;
		}
		Service &v = s[i];
		v.net = &net;
		v.tag = tag;
		v.stats = &stats;
		v.kind = kinds[i];
		v.port = ports[i];
		v.name = names[i];
		v.slot = &g_pool[g_poolUsed];
		v.clients = n;
		v.active.store(0);
		for (uint8_t k = 0; k < n; ++k) {
			Client &c = v.slot[k];
			c.sv = &v;
			c.sock = new (g_sockStore[g_poolUsed + k]) xClient(net);
			c.busy = false;
		}
		g_poolUsed = static_cast<uint8_t>(g_poolUsed + n);
		v.free = osSemaphoreNew(n, n, nullptr);
		osThreadAttr_t a = {};
		a.name = v.name;
		a.stack_size = SERVICE_LISTENER_STACK;
		a.priority = osPriorityNormal;
		osThreadNew(daemon, &v, &a);
	}
}
