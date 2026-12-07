/*
 * cxx_support.cpp — C++'s operator new and delete on FreeRTOS's heap (heap_4:
 * thread-safe, and counted by xPortGetFreeHeapSize()), for the first code
 * in this firmware that allocates with new: PLCTransport's PlcTagRegistry
 * (a std::vector and std::strings, made while tags are registered), with
 * PLC_RETAIN. libstdc++'s own operator new would take newlib's malloc
 * (not thread-safe here) and pull in abort() and with it _kill/_getpid.
 * Out of heap is a fault, as every other: panic() with the place.
 *
 * abort() itself is a panic here as well: libstdc++'s std::__throw_*()
 * (functexcept.o: a std::string from a null pointer, a std::vector too
 * long) call it with -fno-exceptions, and newlib's would bring raise(),
 * _kill() and _getpid().
 */
#include <stddef.h>
#include "FreeRTOS.h"
#include "log.h"

void *operator new(size_t n) {
	void *p = pvPortMalloc(n != 0 ? n : 1);
	if (p == nullptr) panic("operator new: out of FreeRTOS heap");
	return p;
}
void *operator new[](size_t n) { return operator new(n); }
void operator delete(void *p) noexcept { vPortFree(p); }
void operator delete[](void *p) noexcept { vPortFree(p); }
void operator delete(void *p, size_t) noexcept { vPortFree(p); }
void operator delete[](void *p, size_t) noexcept { vPortFree(p); }

extern "C" void abort(void) { panic("abort (a C++ library error)"); }
