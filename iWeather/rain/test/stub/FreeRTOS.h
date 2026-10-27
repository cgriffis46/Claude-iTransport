// Single threaded stand-in for the FreeRTOS calls xRainLogger makes, for
// the host test. Time moves only while the task waits (a blocking
// xStreamBufferReceive() or vTaskDelay()), one tick (1 ms) at a time,
// calling onTick() each tick so the test's "interrupts" (reed switch
// edges) happen at their times. The stream buffer follows FreeRTOS's
// rules as read in its stream_buffer.c (V10.5.1): a receive blocks only on an
// empty buffer, a send wakes the receiver once the trigger level is
// reached, a receive that times out takes what is there.
// task.h and stream_buffer.h include this.
#pragma once
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <deque>
#include <functional>
#include <memory>
#include <vector>

typedef uint32_t TickType_t;
typedef long BaseType_t;
typedef unsigned long UBaseType_t;
typedef void (*TaskFunction_t)(void*);

#define pdTRUE  ((BaseType_t)1)
#define pdFALSE ((BaseType_t)0)
#define pdPASS  pdTRUE
#define pdFAIL  pdFALSE
#define portMAX_DELAY ((TickType_t)0xFFFFFFFFu)
#define portTICK_PERIOD_MS ((TickType_t)1)
#define pdMS_TO_TICKS(ms) ((TickType_t)(ms))
#define tskIDLE_PRIORITY ((UBaseType_t)0)
#define portYIELD_FROM_ISR(x) ((void)(x))

namespace stubrtos {
struct Task { TaskFunction_t fn; const char* name; uint16_t stack; void* arg; UBaseType_t prio; };
inline TickType_t& tick() { static TickType_t t = 0; return t; }
inline std::function<void(TickType_t)>& onTick() { static std::function<void(TickType_t)> f; return f; }
inline Task& task() { static Task t = {nullptr, nullptr, 0, nullptr, 0}; return t; }
inline uint32_t& longestWait() { static uint32_t n = 0; return n; }
inline uint32_t& waits() { static uint32_t n = 0; return n; }
inline bool& woken() { static bool w = false; return w; }    // a send reached the trigger level
inline void advance() {
	++tick();
	if (onTick()) onTick()(tick());
}
} // namespace stubrtos

typedef stubrtos::Task* TaskHandle_t;

inline TickType_t xTaskGetTickCount() { return stubrtos::tick(); }
inline TickType_t xTaskGetTickCountFromISR() { return stubrtos::tick(); }

inline BaseType_t xTaskCreate(TaskFunction_t fn, const char* name, uint16_t stack, void* arg, UBaseType_t prio, TaskHandle_t* out) {
	stubrtos::Task& t = stubrtos::task();
	t.fn = fn; t.name = name; t.stack = stack; t.arg = arg; t.prio = prio;
	if (out) *out = &t;
	return pdPASS;
}

inline void vTaskDelay(TickType_t ticks) {
	++stubrtos::waits();
	if (ticks > stubrtos::longestWait()) stubrtos::longestWait() = ticks;
	for (TickType_t i = 0; i < ticks; ++i) stubrtos::advance();
}

// ---- stream buffers ----
struct StubStream { size_t size, trigger; std::deque<uint8_t> b; };
typedef StubStream* StreamBufferHandle_t;
inline StreamBufferHandle_t xStreamBufferCreate(size_t size, size_t trigger) {
	static std::vector<std::unique_ptr<StubStream>> all;
	all.emplace_back(new StubStream{size, trigger ? trigger : 1, {}});
	return all.back().get();
}
inline size_t xStreamBufferSpacesAvailable(StreamBufferHandle_t s) { return s->size - s->b.size(); }
inline size_t xStreamBufferBytesAvailable(StreamBufferHandle_t s) { return s->b.size(); }
inline size_t xStreamBufferSendFromISR(StreamBufferHandle_t s, const void* data, size_t n, BaseType_t* woken) {
	const size_t room = xStreamBufferSpacesAvailable(s);
	const size_t k = n < room ? n : room;
	const uint8_t* p = static_cast<const uint8_t*>(data);
	for (size_t i = 0; i < k; ++i) s->b.push_back(p[i]);
	if (s->b.size() >= s->trigger) { stubrtos::woken() = true; if (woken) *woken = pdTRUE; }
	return k;
}
inline size_t xStreamBufferReceive(StreamBufferHandle_t s, void* out, size_t n, TickType_t ticks) {
	if (s->b.empty() && ticks) {
		++stubrtos::waits();
		if (ticks > stubrtos::longestWait()) stubrtos::longestWait() = ticks;
		stubrtos::woken() = false;
		for (TickType_t i = 0; i < ticks && !stubrtos::woken(); ++i) stubrtos::advance();
	}
	size_t k = 0;
	uint8_t* p = static_cast<uint8_t*>(out);
	while (k < n && !s->b.empty()) { p[k++] = s->b.front(); s->b.pop_front(); }
	return k;
}
