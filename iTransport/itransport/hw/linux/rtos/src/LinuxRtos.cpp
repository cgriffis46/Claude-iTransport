// The Linux RTOS layer: threads, ticks, the heap, and FreeRTOS's API
// (tasks, queues, semaphores, stream and message buffers, event groups).
// See FreeRTOS.h and hw/linux/rtos/README.md.
#include "LinuxRtosCore.h"

#include <errno.h>
#include <semaphore.h>
#include <signal.h>
#include <sched.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <new>
#include <unordered_set>
#include <vector>

#include "LinuxRtos.h"
#include "event_groups.h"
#include "message_buffer.h"
#include "queue.h"
#include "semphr.h"
#include "stream_buffer.h"

namespace linuxrtos {
namespace detail {

namespace {

// Everything global is made once and never destroyed: detached threads may
// still be running while exit() runs static destructors.
struct Globals {
    std::mutex registry;
    std::unordered_set<linuxrtos_thread*> threads;
    std::atomic<uint32_t> created{0};
    std::atomic<uint32_t> createFailures{0};

    std::recursive_mutex critical;

    std::mutex gateMu;
    std::condition_variable gateCv;
    std::atomic<int> kernel{0};
    sem_t stop;

    std::atomic<size_t> stackMin{64 * 1024};
    std::atomic<unsigned> stackMult{4};

    std::atomic<size_t> heapSize{64u * 1024u * 1024u};
    std::atomic<size_t> heapUsed{0};
    std::atomic<size_t> heapMinFree{64u * 1024u * 1024u};
    std::atomic<uint32_t> heapFailures{0};

    std::atomic<uint32_t> tickOffset{0};
    Clock::time_point epoch = Clock::now();

    Globals() { sem_init(&stop, 0, 0); }
};
Globals& g() {
    static Globals* p = new Globals;
    return *p;
}

// Forgets the thread when it ends, however it ends (return, pthread_exit).
struct ExitGuard {
    linuxrtos_thread* t = nullptr;
    ~ExitGuard() {
        if (t == nullptr) return;
        {
            std::lock_guard<std::mutex> r(g().registry);
            g().threads.erase(t);
        }
        delete t;
    }
};
thread_local ExitGuard tGuard;
thread_local linuxrtos_thread* tSelf = nullptr;

size_t pageSize() {
    static const size_t p = static_cast<size_t>(sysconf(_SC_PAGESIZE));
    return p;
}

void noteStack(linuxrtos_thread* t, bool fresh) {
    pthread_attr_t a;
    if (pthread_getattr_np(pthread_self(), &a) != 0) return;
    void* lo = nullptr;
    size_t size = 0;
    if (pthread_attr_getstack(&a, &lo, &size) == 0 && lo != nullptr) {
        const uintptr_t base = reinterpret_cast<uintptr_t>(lo);
        t->stackLo.store(base);
        t->stackHi.store(base + size);
        t->stackGiven = size;
        if (fresh) {
            // glibc reuses the stacks of ended threads: drop the pages below
            // us, so the ones touched from now on are this thread's own.
            const uintptr_t sp = reinterpret_cast<uintptr_t>(__builtin_frame_address(0));
            const uintptr_t top = (sp - 2 * pageSize()) & ~(pageSize() - 1);
            if (top > base) madvise(lo, top - base, MADV_DONTNEED);
        }
    }
    pthread_attr_destroy(&a);
}

void* trampoline(void* p) {
    linuxrtos_thread* t = static_cast<linuxrtos_thread*>(p);
    tSelf = t;
    tGuard.t = t;
    char shortName[16] = {};   // pthread names hold 15 characters
    const char* n = t->name[0] ? t->name : "rtos";
    memcpy(shortName, n, strnlen(n, sizeof shortName - 1));
    pthread_setname_np(pthread_self(), shortName);
    noteStack(t, true);
    if (t->gated) {
        std::unique_lock<std::mutex> l(g().gateMu);
        g().gateCv.wait(l, [&] { return g().kernel.load() >= 2 || t->kill.load(); });
    }
    t->state.store(eRunning);
    if (!t->kill.load()) t->fn(t->arg);
    t->state.store(eDeleted);
    return nullptr;
}

}  // namespace

std::mutex& registryMutex() { return g().registry; }
bool isLive(linuxrtos_thread* t) { return g().threads.count(t) != 0; }

uint32_t tickNow() {
    const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - g().epoch).count();
    return static_cast<uint32_t>(static_cast<uint64_t>(ms)) + g().tickOffset.load(std::memory_order_relaxed);
}

Deadline deadlineIn(uint32_t ticks) {
    if (ticks == portMAX_DELAY) return Deadline{true, Clock::time_point()};
    return Deadline{false, Clock::now() + std::chrono::milliseconds(ticks)};
}

linuxrtos_thread* self() {
    if (tSelf != nullptr) return tSelf;
    linuxrtos_thread* t = new linuxrtos_thread;
    t->adopted = true;
    t->state.store(eRunning);
    char n[16] = {};
    pthread_getname_np(pthread_self(), n, sizeof n);
    snprintf(t->name, sizeof t->name, "%s", n);
    noteStack(t, false);
    {
        std::lock_guard<std::mutex> r(g().registry);
        g().threads.insert(t);
    }
    tSelf = t;
    tGuard.t = t;
    return t;
}

void exitSelf() {
    if (tSelf) tSelf->state.store(eDeleted);
    pthread_exit(nullptr);
}

linuxrtos_thread* createThread(TaskFunction_t fn, void* arg, const char* name, size_t stackBytes,
                               uint32_t priority) {
    if (fn == nullptr) return nullptr;
    linuxrtos_thread* t = new (std::nothrow) linuxrtos_thread;
    if (t == nullptr) {
        ++g().createFailures;
        return nullptr;
    }
    t->fn = fn;
    t->arg = arg;
    t->priority.store(priority);
    t->stackAsked = stackBytes;
    if (name) snprintf(t->name, sizeof t->name, "%s", name);

    size_t want = stackBytes * g().stackMult.load();
    if (want < g().stackMin.load()) want = g().stackMin.load();
    const size_t minimum = static_cast<size_t>(PTHREAD_STACK_MIN);
    if (want < minimum) want = minimum;
    want = (want + pageSize() - 1) & ~(pageSize() - 1);

    pthread_attr_t a;
    pthread_attr_init(&a);
    pthread_attr_setdetachstate(&a, PTHREAD_CREATE_DETACHED);
    pthread_attr_setstacksize(&a, want);
    {
        // Registered first, so the handle is good the moment it's returned,
        // and gated under the gate's lock so a start in between is seen.
        std::lock_guard<std::mutex> r(g().registry);
        g().threads.insert(t);
    }
    {
        std::lock_guard<std::mutex> gl(g().gateMu);
        t->gated = (g().kernel.load() == 1);
    }
    pthread_t pt;
    const int rc = pthread_create(&pt, &a, trampoline, t);
    pthread_attr_destroy(&a);
    if (rc != 0) {
        {
            std::lock_guard<std::mutex> r(g().registry);
            g().threads.erase(t);
        }
        delete t;
        ++g().createFailures;
        return nullptr;
    }
    ++g().created;
    return t;
}

bool terminate(linuxrtos_thread* t) {
    std::lock_guard<std::mutex> r(g().registry);
    if (t == nullptr || !isLive(t)) return false;
    t->kill.store(true);
    std::mutex* mu = nullptr;
    std::condition_variable* cv = nullptr;
    {
        std::lock_guard<std::mutex> tl(t->m);
        mu = t->waitMu;
        cv = t->waitCv;
        t->cv.notify_all();
    }
    if (mu != nullptr) {
        std::lock_guard<std::mutex> ol(*mu);
        cv->notify_all();
    }
    {
        std::lock_guard<std::mutex> gl(g().gateMu);
        g().gateCv.notify_all();
    }
    return true;
}

size_t stackUnusedBytes(linuxrtos_thread* t) {
    size_t unused = 0;
    withThread(t, [&](linuxrtos_thread* th) {
        const uintptr_t lo = th->stackLo.load(), hi = th->stackHi.load();
        if (lo == 0 || hi <= lo) return;
        const size_t ps = pageSize();
        const size_t pages = (hi - lo + ps - 1) / ps;
        std::vector<unsigned char> v(pages);
        if (mincore(reinterpret_cast<void*>(lo), hi - lo, v.data()) != 0) return;
        size_t i = 0;
        while (i < pages && (v[i] & 1) == 0) ++i;
        unused = i * ps;
    });
    return unused;
}

uint32_t threadCount() {
    std::lock_guard<std::mutex> r(g().registry);
    return static_cast<uint32_t>(g().threads.size());
}

int kernelState() { return g().kernel.load(); }

bool kernelInitialize() {
    int expect = 0;
    return g().kernel.compare_exchange_strong(expect, 1);
}

void kernelStartAndWait() {
    {
        std::lock_guard<std::mutex> gl(g().gateMu);
        g().kernel.store(2);
        g().gateCv.notify_all();
    }
    while (sem_wait(&g().stop) != 0 && errno == EINTR) {
    }
}

}  // namespace detail
}  // namespace linuxrtos

using namespace linuxrtos::detail;

// ---- what LinuxRtos.h adds ---------------------------------------------------

extern "C" {

void linuxrtos_set_heap_size(size_t bytes) {
    g().heapSize.store(bytes);
    const size_t used = g().heapUsed.load();
    g().heapMinFree.store(bytes > used ? bytes - used : 0);
}

void linuxrtos_set_stack_policy(size_t minBytes, unsigned multiplier) {
    g().stackMin.store(minBytes);
    g().stackMult.store(multiplier ? multiplier : 1);
}

void linuxrtos_request_stop(void) { sem_post(&g().stop); }

static void onStopSignal(int) { linuxrtos_request_stop(); }

int linuxrtos_stop_on_signals(void) {
    struct sigaction sa;
    memset(&sa, 0, sizeof sa);
    sa.sa_handler = onStopSignal;
    sigemptyset(&sa.sa_mask);
    if (sigaction(SIGTERM, &sa, nullptr) != 0) return -1;
    if (sigaction(SIGINT, &sa, nullptr) != 0) return -1;
    return 0;
}

void linuxrtos_add_tick_offset(uint32_t ticks) { g().tickOffset.fetch_add(ticks); }

void linuxrtos_get_stats(linuxrtos_stats_t* out) {
    if (out == nullptr) return;
    out->threads = threadCount();
    out->threadsCreated = g().created.load();
    out->createFailures = g().createFailures.load();
    out->heapSize = g().heapSize.load();
    out->heapUsed = g().heapUsed.load();
    out->heapMinFree = g().heapMinFree.load();
    out->heapFailures = g().heapFailures.load();
}

void linuxrtos_assert_failed(const char* file, int line, const char* expr) {
    fprintf(stderr, "configASSERT(%s) failed at %s:%d\n", expr, file, line);
    fflush(stderr);
    abort();
}

// ---- port: critical sections, yield, heap -----------------------------------

void vPortEnterCritical(void) { g().critical.lock(); }
void vPortExitCritical(void) { g().critical.unlock(); }
void vPortYield(void) { sched_yield(); }

namespace {
// A header in front of each block keeps its size; 16 bytes so the block
// stays aligned for anything malloc() would align it for.
struct alignas(16) BlockHeader {
    size_t size;
};
}  // namespace

void* pvPortMalloc(size_t bytes) {
    if (bytes == 0) return nullptr;   // as heap_4
    const size_t total = bytes + sizeof(BlockHeader);
    if (total < bytes) return nullptr;
    size_t used = g().heapUsed.load();
    for (;;) {
        const size_t limit = g().heapSize.load();
        if (used + total > limit || used + total < used) {
            ++g().heapFailures;
            return nullptr;
        }
        if (g().heapUsed.compare_exchange_weak(used, used + total)) break;
    }
    void* p = malloc(total);
    if (p == nullptr) {
        g().heapUsed.fetch_sub(total);
        ++g().heapFailures;
        return nullptr;
    }
    const size_t limit = g().heapSize.load();
    const size_t nowUsed = g().heapUsed.load();
    const size_t free = limit > nowUsed ? limit - nowUsed : 0;
    size_t lowest = g().heapMinFree.load();
    while (free < lowest && !g().heapMinFree.compare_exchange_weak(lowest, free)) {
    }
    static_cast<BlockHeader*>(p)->size = total;
    return static_cast<BlockHeader*>(p) + 1;
}

void vPortFree(void* p) {
    if (p == nullptr) return;
    BlockHeader* h = static_cast<BlockHeader*>(p) - 1;
    const size_t total = h->size;
    explicit_bzero(h, total);   // configHEAP_CLEAR_MEMORY_ON_FREE
    g().heapUsed.fetch_sub(total);
    free(h);
}

size_t xPortGetFreeHeapSize(void) {
    const size_t limit = g().heapSize.load(), used = g().heapUsed.load();
    return limit > used ? limit - used : 0;
}

size_t xPortGetMinimumEverFreeHeapSize(void) { return g().heapMinFree.load(); }

// ---- tasks ------------------------------------------------------------------

BaseType_t xTaskCreate(TaskFunction_t fn, const char* name, configSTACK_DEPTH_TYPE depthWords, void* arg,
                       UBaseType_t priority, TaskHandle_t* created) {
    linuxrtos_thread* t =
        createThread(fn, arg, name, static_cast<size_t>(depthWords) * sizeof(StackType_t),
                     static_cast<uint32_t>(priority));
    if (created) *created = t;
    return t ? pdPASS : pdFAIL;
}

void vTaskDelete(TaskHandle_t task) {
    if (task == nullptr || task == self()) exitSelf();
    terminate(task);
}

TaskHandle_t xTaskGetCurrentTaskHandle(void) { return self(); }
TickType_t xTaskGetTickCount(void) { return tickNow(); }
TickType_t xTaskGetTickCountFromISR(void) { return tickNow(); }

void vTaskDelay(TickType_t ticks) {
    linuxrtos_thread* me = self();
    if (ticks == 0) {
        sched_yield();
        if (me->kill.load()) exitSelf();
        return;
    }
    std::unique_lock<std::mutex> l(me->m);
    waitOn(me, l, me->cv, deadlineIn(ticks), [] { return false; });
}

BaseType_t xTaskDelayUntil(TickType_t* previous, TickType_t increment) {
    configASSERT(previous != nullptr && increment > 0);
    const TickType_t target = *previous + increment;
    *previous = target;
    const int32_t left = static_cast<int32_t>(target - tickNow());
    if (left <= 0) return pdFALSE;
    vTaskDelay(static_cast<TickType_t>(left));
    return pdTRUE;
}

void vTaskStartScheduler(void) { kernelStartAndWait(); }
void vTaskEndScheduler(void) { linuxrtos_request_stop(); }

const char* pcTaskGetName(TaskHandle_t task) {
    linuxrtos_thread* t = task ? task : self();
    const char* n = nullptr;
    withThread(t, [&](linuxrtos_thread* th) { n = th->name; });
    return n;
}

UBaseType_t uxTaskGetStackHighWaterMark(TaskHandle_t task) {
    return static_cast<UBaseType_t>(stackUnusedBytes(task ? task : self()) / sizeof(StackType_t));
}

UBaseType_t uxTaskPriorityGet(TaskHandle_t task) {
    UBaseType_t p = 0;
    withThread(task ? task : self(), [&](linuxrtos_thread* th) { p = th->priority.load(); });
    return p;
}

void vTaskPrioritySet(TaskHandle_t task, UBaseType_t priority) {
    withThread(task ? task : self(), [&](linuxrtos_thread* th) { th->priority.store(static_cast<uint32_t>(priority)); });
}

eTaskState eTaskGetState(TaskHandle_t task) {
    int s = eInvalid;
    withThread(task, [&](linuxrtos_thread* th) { s = th->state.load(); });
    return static_cast<eTaskState>(s);
}

UBaseType_t uxTaskGetNumberOfTasks(void) { return threadCount(); }

void vTaskSuspendAll(void) { g().critical.lock(); }
BaseType_t xTaskResumeAll(void) {
    g().critical.unlock();
    return pdFALSE;
}

// ---- notifications (index 0) ------------------------------------------------

uint32_t ulTaskNotifyTake(BaseType_t clearOnExit, TickType_t ticks) {
    linuxrtos_thread* me = self();
    std::unique_lock<std::mutex> l(me->m);
    if (me->notifyValue == 0 && ticks != 0) {
        waitOn(me, l, me->cv, deadlineIn(ticks), [&] { return me->notifyValue != 0; });
    }
    const uint32_t v = me->notifyValue;
    if (v != 0) me->notifyValue = clearOnExit ? 0 : v - 1;
    me->notifyPending = false;
    return v;
}

static BaseType_t notifyThread(linuxrtos_thread* task, uint32_t value, eNotifyAction action, uint32_t* previous) {
    BaseType_t rc = pdFAIL;
    withThread(task, [&](linuxrtos_thread* t) {
        std::lock_guard<std::mutex> tl(t->m);
        if (previous) *previous = t->notifyValue;
        rc = pdPASS;
        switch (action) {
            case eNoAction: break;
            case eSetBits: t->notifyValue |= value; break;
            case eIncrement: ++t->notifyValue; break;
            case eSetValueWithOverwrite: t->notifyValue = value; break;
            case eSetValueWithoutOverwrite:
                if (t->notifyPending) rc = pdFAIL;
                else t->notifyValue = value;
                break;
        }
        if (rc == pdPASS) {
            t->notifyPending = true;
            t->cv.notify_all();
        }
    });
    return rc;
}

BaseType_t xTaskNotifyGive(TaskHandle_t task) { return notifyThread(task, 0, eIncrement, nullptr); }

void vTaskNotifyGiveFromISR(TaskHandle_t task, BaseType_t* woken) {
    if (woken) *woken = pdFALSE;
    notifyThread(task, 0, eIncrement, nullptr);
}

BaseType_t xTaskNotify(TaskHandle_t task, uint32_t value, eNotifyAction action) {
    return notifyThread(task, value, action, nullptr);
}

BaseType_t xTaskNotifyFromISR(TaskHandle_t task, uint32_t value, eNotifyAction action, BaseType_t* woken) {
    if (woken) *woken = pdFALSE;
    return notifyThread(task, value, action, nullptr);
}

BaseType_t xTaskNotifyAndQuery(TaskHandle_t task, uint32_t value, eNotifyAction action, uint32_t* previous) {
    return notifyThread(task, value, action, previous);
}

BaseType_t xTaskNotifyWait(uint32_t clearOnEntry, uint32_t clearOnExit, uint32_t* value, TickType_t ticks) {
    linuxrtos_thread* me = self();
    std::unique_lock<std::mutex> l(me->m);
    if (!me->notifyPending) {
        me->notifyValue &= ~clearOnEntry;
        if (ticks != 0) waitOn(me, l, me->cv, deadlineIn(ticks), [&] { return me->notifyPending; });
    }
    if (value) *value = me->notifyValue;
    if (!me->notifyPending) return pdFALSE;
    me->notifyValue &= ~clearOnExit;
    me->notifyPending = false;
    return pdTRUE;
}

BaseType_t xTaskNotifyStateClear(TaskHandle_t task) {
    BaseType_t was = pdFALSE;
    withThread(task ? task : self(), [&](linuxrtos_thread* t) {
        std::lock_guard<std::mutex> tl(t->m);
        was = t->notifyPending ? pdTRUE : pdFALSE;
        t->notifyPending = false;
    });
    return was;
}

uint32_t ulTaskNotifyValueClear(TaskHandle_t task, uint32_t bits) {
    uint32_t before = 0;
    withThread(task ? task : self(), [&](linuxrtos_thread* t) {
        std::lock_guard<std::mutex> tl(t->m);
        before = t->notifyValue;
        t->notifyValue &= ~bits;
    });
    return before;
}

}  // extern "C"

// ---- queues, semaphores, mutexes ----------------------------------------------

// QueueDefinition is in LinuxRtosCore.h (CMSIS's message queues read it).

namespace {

QueueHandle_t newQueue(QueueDefinition::Kind kind, size_t length, size_t item, size_t initial) {
    QueueDefinition* q = new (std::nothrow) QueueDefinition;
    if (q == nullptr) return nullptr;
    q->kind = kind;
    q->length = length;
    q->item = item;
    q->count = initial;
    if (item != 0) {
        q->storage = static_cast<uint8_t*>(pvPortMalloc(length * item));
        if (q->storage == nullptr) {
            delete q;
            return nullptr;
        }
    }
    return q;
}

// Copies an item in; the caller holds q->m and there is room.
void putItem(QueueDefinition* q, const void* item, bool front) {
    size_t slot;
    if (front) {
        q->head = (q->head + q->length - 1) % q->length;
        slot = q->head;
    } else {
        slot = (q->head + q->count) % q->length;
    }
    memcpy(q->storage + slot * q->item, item, q->item);
    ++q->count;
}

BaseType_t queueSend(QueueHandle_t q, const void* item, TickType_t ticks, bool front) {
    configASSERT(q != nullptr && q->kind == QueueDefinition::Queue);
    linuxrtos_thread* me = ticks ? self() : nullptr;
    std::unique_lock<std::mutex> l(q->m);
    if (q->count >= q->length) {
        if (ticks == 0) return errQUEUE_FULL;
        if (!waitOn(me, l, q->cv, deadlineIn(ticks), [&] { return q->count < q->length; })) return errQUEUE_FULL;
    }
    putItem(q, item, front);
    q->cv.notify_all();
    return pdPASS;
}

BaseType_t queueReceive(QueueHandle_t q, void* out, TickType_t ticks, bool peek) {
    configASSERT(q != nullptr && q->kind == QueueDefinition::Queue);
    linuxrtos_thread* me = ticks ? self() : nullptr;
    std::unique_lock<std::mutex> l(q->m);
    if (q->count == 0) {
        if (ticks == 0) return errQUEUE_EMPTY;
        if (!waitOn(me, l, q->cv, deadlineIn(ticks), [&] { return q->count != 0; })) return errQUEUE_EMPTY;
    }
    memcpy(out, q->storage + q->head * q->item, q->item);
    if (!peek) {
        q->head = (q->head + 1) % q->length;
        --q->count;
        q->cv.notify_all();
    }
    return pdPASS;
}

}  // namespace

extern "C" {

QueueHandle_t xQueueCreate(UBaseType_t length, UBaseType_t itemSize) {
    if (length == 0 || itemSize == 0) return nullptr;
    return newQueue(QueueDefinition::Queue, length, itemSize, 0);
}

void vQueueDelete(QueueHandle_t q) {
    if (q == nullptr) return;
    if (q->storage) vPortFree(q->storage);
    delete q;
}

BaseType_t xQueueReset(QueueHandle_t q) {
    configASSERT(q != nullptr);
    std::lock_guard<std::mutex> l(q->m);
    if (q->kind == QueueDefinition::Queue) {
        q->count = 0;
        q->head = 0;
    }
    q->cv.notify_all();
    return pdPASS;
}

BaseType_t xQueueSend(QueueHandle_t q, const void* item, TickType_t ticks) { return queueSend(q, item, ticks, false); }
BaseType_t xQueueSendToBack(QueueHandle_t q, const void* item, TickType_t ticks) { return queueSend(q, item, ticks, false); }
BaseType_t xQueueSendToFront(QueueHandle_t q, const void* item, TickType_t ticks) { return queueSend(q, item, ticks, true); }

BaseType_t xQueueOverwrite(QueueHandle_t q, const void* item) {
    configASSERT(q != nullptr && q->kind == QueueDefinition::Queue && q->length == 1);
    std::lock_guard<std::mutex> l(q->m);
    q->count = 0;
    q->head = 0;
    putItem(q, item, false);
    q->cv.notify_all();
    return pdPASS;
}

BaseType_t xQueueSendFromISR(QueueHandle_t q, const void* item, BaseType_t* woken) {
    if (woken) *woken = pdFALSE;
    return queueSend(q, item, 0, false);
}
BaseType_t xQueueSendToBackFromISR(QueueHandle_t q, const void* item, BaseType_t* woken) {
    return xQueueSendFromISR(q, item, woken);
}
BaseType_t xQueueSendToFrontFromISR(QueueHandle_t q, const void* item, BaseType_t* woken) {
    if (woken) *woken = pdFALSE;
    return queueSend(q, item, 0, true);
}
BaseType_t xQueueOverwriteFromISR(QueueHandle_t q, const void* item, BaseType_t* woken) {
    if (woken) *woken = pdFALSE;
    return xQueueOverwrite(q, item);
}

BaseType_t xQueueReceive(QueueHandle_t q, void* out, TickType_t ticks) { return queueReceive(q, out, ticks, false); }
BaseType_t xQueuePeek(QueueHandle_t q, void* out, TickType_t ticks) { return queueReceive(q, out, ticks, true); }
BaseType_t xQueueReceiveFromISR(QueueHandle_t q, void* out, BaseType_t* woken) {
    if (woken) *woken = pdFALSE;
    return queueReceive(q, out, 0, false);
}

UBaseType_t uxQueueMessagesWaiting(QueueHandle_t q) {
    configASSERT(q != nullptr);
    std::lock_guard<std::mutex> l(q->m);
    return q->count;
}
UBaseType_t uxQueueMessagesWaitingFromISR(QueueHandle_t q) { return uxQueueMessagesWaiting(q); }
UBaseType_t uxQueueSpacesAvailable(QueueHandle_t q) {
    configASSERT(q != nullptr);
    std::lock_guard<std::mutex> l(q->m);
    return q->length - q->count;
}

SemaphoreHandle_t xSemaphoreCreateMutex(void) { return newQueue(QueueDefinition::Mutex, 1, 0, 1); }
SemaphoreHandle_t xSemaphoreCreateRecursiveMutex(void) { return newQueue(QueueDefinition::Recursive, 1, 0, 1); }
SemaphoreHandle_t xSemaphoreCreateBinary(void) { return newQueue(QueueDefinition::Binary, 1, 0, 0); }
SemaphoreHandle_t xSemaphoreCreateCounting(UBaseType_t max, UBaseType_t initial) {
    if (max == 0 || initial > max) return nullptr;
    return newQueue(QueueDefinition::Counting, max, 0, initial);
}
void vSemaphoreDelete(SemaphoreHandle_t s) { vQueueDelete(s); }

static BaseType_t semTake(SemaphoreHandle_t s, TickType_t ticks, linuxrtos_thread* me) {
    std::unique_lock<std::mutex> l(s->m);
    if (s->count == 0) {
        if (ticks == 0) return pdFAIL;
        if (!waitOn(me, l, s->cv, deadlineIn(ticks), [&] { return s->count != 0; })) return pdFAIL;
    }
    --s->count;
    if (s->kind == QueueDefinition::Mutex || s->kind == QueueDefinition::Recursive) {
        s->owner = me;
        s->depth = 1;
    }
    return pdPASS;
}

BaseType_t xSemaphoreTake(SemaphoreHandle_t s, TickType_t ticks) {
    configASSERT(s != nullptr && s->kind != QueueDefinition::Queue);
    return semTake(s, ticks, self());
}

BaseType_t xSemaphoreGive(SemaphoreHandle_t s) {
    configASSERT(s != nullptr && s->kind != QueueDefinition::Queue);
    const bool isMutex = s->kind == QueueDefinition::Mutex || s->kind == QueueDefinition::Recursive;
    linuxrtos_thread* me = isMutex ? self() : nullptr;
    std::lock_guard<std::mutex> l(s->m);
    if (isMutex) {
        if (s->owner != me) return pdFAIL;   // not the holder
        s->owner = nullptr;
        s->depth = 0;
    } else if (s->count >= s->length) {
        return pdFAIL;   // already at its maximum
    }
    ++s->count;
    s->cv.notify_all();
    return pdPASS;
}

BaseType_t xSemaphoreTakeRecursive(SemaphoreHandle_t s, TickType_t ticks) {
    configASSERT(s != nullptr && s->kind == QueueDefinition::Recursive);
    linuxrtos_thread* me = self();
    {
        std::lock_guard<std::mutex> l(s->m);
        if (s->owner == me) {
            ++s->depth;
            return pdPASS;
        }
    }
    return semTake(s, ticks, me);
}

BaseType_t xSemaphoreGiveRecursive(SemaphoreHandle_t s) {
    configASSERT(s != nullptr && s->kind == QueueDefinition::Recursive);
    linuxrtos_thread* me = self();
    std::lock_guard<std::mutex> l(s->m);
    if (s->owner != me) return pdFAIL;
    if (--s->depth == 0) {
        s->owner = nullptr;
        s->count = 1;
        s->cv.notify_all();
    }
    return pdPASS;
}

BaseType_t xSemaphoreGiveFromISR(SemaphoreHandle_t s, BaseType_t* woken) {
    configASSERT(s != nullptr && (s->kind == QueueDefinition::Binary || s->kind == QueueDefinition::Counting));
    if (woken) *woken = pdFALSE;
    return xSemaphoreGive(s);
}

BaseType_t xSemaphoreTakeFromISR(SemaphoreHandle_t s, BaseType_t* woken) {
    configASSERT(s != nullptr && (s->kind == QueueDefinition::Binary || s->kind == QueueDefinition::Counting));
    if (woken) *woken = pdFALSE;
    return semTake(s, 0, nullptr);
}

UBaseType_t uxSemaphoreGetCount(SemaphoreHandle_t s) {
    configASSERT(s != nullptr);
    std::lock_guard<std::mutex> l(s->m);
    return s->count;
}

TaskHandle_t xSemaphoreGetMutexHolder(SemaphoreHandle_t s) {
    configASSERT(s != nullptr);
    std::lock_guard<std::mutex> l(s->m);
    return s->owner;
}

}  // extern "C"

// ---- stream and message buffers -----------------------------------------------

struct StreamBufferDef_t {
    std::mutex m;
    std::condition_variable cv;
    bool message = false;
    size_t cap = 0;
    size_t trigger = 1;
    uint8_t* buf = nullptr;
    size_t head = 0, used = 0;
    int waiting = 0;   // tasks blocked on it (a reset is refused meanwhile)
};

namespace {

constexpr size_t kMessageLengthBytes = 4;   // a size_t on a 32-bit MCU

void ringWrite(StreamBufferDef_t* b, const void* data, size_t n) {
    const uint8_t* p = static_cast<const uint8_t*>(data);
    size_t at = (b->head + b->used) % b->cap;
    for (size_t done = 0; done < n;) {
        const size_t run = std::min(n - done, b->cap - at);
        memcpy(b->buf + at, p + done, run);
        done += run;
        at = (at + run) % b->cap;
    }
    b->used += n;
}

void ringPeek(const StreamBufferDef_t* b, size_t offset, void* out, size_t n) {
    uint8_t* p = static_cast<uint8_t*>(out);
    size_t at = (b->head + offset) % b->cap;
    for (size_t done = 0; done < n;) {
        const size_t run = std::min(n - done, b->cap - at);
        memcpy(p + done, b->buf + at, run);
        done += run;
        at = (at + run) % b->cap;
    }
}

void ringDrop(StreamBufferDef_t* b, size_t n) {
    // Read data doesn't stay behind in the buffer.
    size_t at = b->head;
    for (size_t done = 0; done < n;) {
        const size_t run = std::min(n - done, b->cap - at);
        explicit_bzero(b->buf + at, run);
        done += run;
        at = (at + run) % b->cap;
    }
    b->head = (b->head + n) % b->cap;
    b->used -= n;
}

StreamBufferHandle_t newBuffer(size_t bytes, size_t trigger, bool message) {
    if (bytes == 0) return nullptr;
    StreamBufferDef_t* b = new (std::nothrow) StreamBufferDef_t;
    if (b == nullptr) return nullptr;
    b->buf = static_cast<uint8_t*>(pvPortMalloc(bytes));
    if (b->buf == nullptr) {
        delete b;
        return nullptr;
    }
    memset(b->buf, 0, bytes);
    b->cap = bytes;
    b->message = message;
    b->trigger = trigger == 0 ? 1 : (trigger > bytes ? bytes : trigger);
    return b;
}

size_t streamSend(StreamBufferHandle_t b, const void* data, size_t len, TickType_t ticks) {
    configASSERT(b != nullptr && !b->message);
    if (len == 0) return 0;
    linuxrtos_thread* me = ticks ? self() : nullptr;
    std::unique_lock<std::mutex> l(b->m);
    const size_t required = std::min(len, b->cap);
    if (b->cap - b->used < required && ticks != 0) {
        ++b->waiting;
        waitOn(me, l, b->cv, deadlineIn(ticks), [&] { return b->cap - b->used >= required; });
        --b->waiting;
    }
    const size_t n = std::min(len, b->cap - b->used);
    if (n == 0) return 0;
    ringWrite(b, data, n);
    b->cv.notify_all();
    return n;
}

size_t streamReceive(StreamBufferHandle_t b, void* buf, size_t len, TickType_t ticks) {
    configASSERT(b != nullptr && !b->message);
    linuxrtos_thread* me = ticks ? self() : nullptr;
    std::unique_lock<std::mutex> l(b->m);
    if (b->used == 0 && ticks != 0) {
        ++b->waiting;
        waitOn(me, l, b->cv, deadlineIn(ticks), [&] { return b->used >= b->trigger; });
        --b->waiting;
    }
    const size_t n = std::min(len, b->used);
    if (n == 0) return 0;
    ringPeek(b, 0, buf, n);
    ringDrop(b, n);
    b->cv.notify_all();
    return n;
}

uint32_t nextMessageLength(const StreamBufferDef_t* b) {
    uint8_t h[kMessageLengthBytes];
    ringPeek(b, 0, h, sizeof h);
    return static_cast<uint32_t>(h[0]) | static_cast<uint32_t>(h[1]) << 8 | static_cast<uint32_t>(h[2]) << 16 |
           static_cast<uint32_t>(h[3]) << 24;
}

size_t messageSend(MessageBufferHandle_t b, const void* data, size_t len, TickType_t ticks) {
    configASSERT(b != nullptr && b->message);
    const size_t required = len + kMessageLengthBytes;
    if (required > b->cap || len > 0xFFFFFFFFu) return 0;
    linuxrtos_thread* me = ticks ? self() : nullptr;
    std::unique_lock<std::mutex> l(b->m);
    if (b->cap - b->used < required) {
        if (ticks == 0) return 0;
        ++b->waiting;
        const bool room = waitOn(me, l, b->cv, deadlineIn(ticks), [&] { return b->cap - b->used >= required; });
        --b->waiting;
        if (!room) return 0;
    }
    const uint8_t h[kMessageLengthBytes] = {static_cast<uint8_t>(len), static_cast<uint8_t>(len >> 8),
                                           static_cast<uint8_t>(len >> 16), static_cast<uint8_t>(len >> 24)};
    ringWrite(b, h, sizeof h);
    ringWrite(b, data, len);
    b->cv.notify_all();
    return len;
}

size_t messageReceive(MessageBufferHandle_t b, void* buf, size_t cap, TickType_t ticks) {
    configASSERT(b != nullptr && b->message);
    linuxrtos_thread* me = ticks ? self() : nullptr;
    std::unique_lock<std::mutex> l(b->m);
    if (b->used == 0) {
        if (ticks == 0) return 0;
        ++b->waiting;
        const bool got = waitOn(me, l, b->cv, deadlineIn(ticks), [&] { return b->used != 0; });
        --b->waiting;
        if (!got) return 0;
    }
    const size_t n = nextMessageLength(b);
    if (n > cap) return 0;
    ringDrop(b, kMessageLengthBytes);
    ringPeek(b, 0, buf, n);
    ringDrop(b, n);
    b->cv.notify_all();
    return n;
}

BaseType_t bufferReset(StreamBufferHandle_t b) {
    configASSERT(b != nullptr);
    std::lock_guard<std::mutex> l(b->m);
    if (b->waiting != 0) return pdFAIL;   // as FreeRTOS: not while a task waits on it
    explicit_bzero(b->buf, b->cap);
    b->head = 0;
    b->used = 0;
    b->cv.notify_all();
    return pdPASS;
}

void bufferDelete(StreamBufferHandle_t b) {
    if (b == nullptr) return;
    vPortFree(b->buf);
    delete b;
}

}  // namespace

extern "C" {

StreamBufferHandle_t xStreamBufferCreate(size_t bytes, size_t triggerLevel) { return newBuffer(bytes, triggerLevel, false); }
void vStreamBufferDelete(StreamBufferHandle_t b) { bufferDelete(b); }
size_t xStreamBufferSend(StreamBufferHandle_t b, const void* data, size_t len, TickType_t ticks) {
    return streamSend(b, data, len, ticks);
}
size_t xStreamBufferSendFromISR(StreamBufferHandle_t b, const void* data, size_t len, BaseType_t* woken) {
    if (woken) *woken = pdFALSE;
    return streamSend(b, data, len, 0);
}
size_t xStreamBufferReceive(StreamBufferHandle_t b, void* buf, size_t len, TickType_t ticks) {
    return streamReceive(b, buf, len, ticks);
}
size_t xStreamBufferReceiveFromISR(StreamBufferHandle_t b, void* buf, size_t len, BaseType_t* woken) {
    if (woken) *woken = pdFALSE;
    return streamReceive(b, buf, len, 0);
}
size_t xStreamBufferBytesAvailable(StreamBufferHandle_t b) {
    configASSERT(b != nullptr);
    std::lock_guard<std::mutex> l(b->m);
    return b->used;
}
size_t xStreamBufferSpacesAvailable(StreamBufferHandle_t b) {
    configASSERT(b != nullptr);
    std::lock_guard<std::mutex> l(b->m);
    return b->cap - b->used;
}
BaseType_t xStreamBufferIsEmpty(StreamBufferHandle_t b) { return xStreamBufferBytesAvailable(b) == 0 ? pdTRUE : pdFALSE; }
BaseType_t xStreamBufferIsFull(StreamBufferHandle_t b) { return xStreamBufferSpacesAvailable(b) == 0 ? pdTRUE : pdFALSE; }
BaseType_t xStreamBufferReset(StreamBufferHandle_t b) { return bufferReset(b); }
BaseType_t xStreamBufferSetTriggerLevel(StreamBufferHandle_t b, size_t triggerLevel) {
    configASSERT(b != nullptr);
    std::lock_guard<std::mutex> l(b->m);
    if (triggerLevel > b->cap) return pdFALSE;
    b->trigger = triggerLevel == 0 ? 1 : triggerLevel;
    b->cv.notify_all();
    return pdTRUE;
}

MessageBufferHandle_t xMessageBufferCreate(size_t bytes) {
    if (bytes <= kMessageLengthBytes) return nullptr;
    return newBuffer(bytes, 1, true);
}
void vMessageBufferDelete(MessageBufferHandle_t b) { bufferDelete(b); }
size_t xMessageBufferSend(MessageBufferHandle_t b, const void* data, size_t len, TickType_t ticks) {
    return messageSend(b, data, len, ticks);
}
size_t xMessageBufferSendFromISR(MessageBufferHandle_t b, const void* data, size_t len, BaseType_t* woken) {
    if (woken) *woken = pdFALSE;
    return messageSend(b, data, len, 0);
}
size_t xMessageBufferReceive(MessageBufferHandle_t b, void* buf, size_t cap, TickType_t ticks) {
    return messageReceive(b, buf, cap, ticks);
}
size_t xMessageBufferReceiveFromISR(MessageBufferHandle_t b, void* buf, size_t cap, BaseType_t* woken) {
    if (woken) *woken = pdFALSE;
    return messageReceive(b, buf, cap, 0);
}
size_t xMessageBufferSpacesAvailable(MessageBufferHandle_t b) {
    configASSERT(b != nullptr && b->message);
    std::lock_guard<std::mutex> l(b->m);
    return b->cap - b->used;
}
size_t xMessageBufferNextLengthBytes(MessageBufferHandle_t b) {
    configASSERT(b != nullptr && b->message);
    std::lock_guard<std::mutex> l(b->m);
    return b->used ? nextMessageLength(b) : 0;
}
BaseType_t xMessageBufferIsEmpty(MessageBufferHandle_t b) {
    configASSERT(b != nullptr && b->message);
    std::lock_guard<std::mutex> l(b->m);
    return b->used == 0 ? pdTRUE : pdFALSE;
}
BaseType_t xMessageBufferReset(MessageBufferHandle_t b) { return bufferReset(b); }

}  // extern "C"

// ---- event groups ---------------------------------------------------------------

namespace {
constexpr EventBits_t kEventBitsMask = 0x00FFFFFFu;   // 24 bits, as with 32-bit ticks

struct EventWaiter {
    EventBits_t want;
    bool all;
    bool clear;
    bool done;
    EventBits_t result;
};
bool satisfied(EventBits_t bits, EventBits_t want, bool all) {
    return all ? (bits & want) == want : (bits & want) != 0;
}
}  // namespace

struct EventGroupDef_t {
    std::mutex m;
    std::condition_variable cv;
    EventBits_t bits = 0;
    std::vector<EventWaiter*> waiters;
};

extern "C" {

EventGroupHandle_t xEventGroupCreate(void) { return new (std::nothrow) EventGroupDef_t; }
void vEventGroupDelete(EventGroupHandle_t eg) { delete eg; }

EventBits_t xEventGroupSetBits(EventGroupHandle_t eg, EventBits_t bits) {
    configASSERT(eg != nullptr && (bits & ~kEventBitsMask) == 0);
    std::lock_guard<std::mutex> l(eg->m);
    eg->bits |= bits;
    EventBits_t clear = 0;
    for (EventWaiter* w : eg->waiters) {
        if (w->done || !satisfied(eg->bits, w->want, w->all)) continue;
        w->done = true;
        w->result = eg->bits;
        if (w->clear) clear |= w->want;
    }
    eg->bits &= ~clear;
    eg->cv.notify_all();
    return eg->bits;
}

BaseType_t xEventGroupSetBitsFromISR(EventGroupHandle_t eg, EventBits_t bits, BaseType_t* woken) {
    if (woken) *woken = pdFALSE;
    xEventGroupSetBits(eg, bits);
    return pdPASS;
}

EventBits_t xEventGroupClearBits(EventGroupHandle_t eg, EventBits_t bits) {
    configASSERT(eg != nullptr && (bits & ~kEventBitsMask) == 0);
    std::lock_guard<std::mutex> l(eg->m);
    const EventBits_t before = eg->bits;
    eg->bits &= ~bits;
    return before;
}

BaseType_t xEventGroupClearBitsFromISR(EventGroupHandle_t eg, EventBits_t bits) {
    xEventGroupClearBits(eg, bits);
    return pdPASS;
}

EventBits_t xEventGroupGetBits(EventGroupHandle_t eg) {
    configASSERT(eg != nullptr);
    std::lock_guard<std::mutex> l(eg->m);
    return eg->bits;
}
EventBits_t xEventGroupGetBitsFromISR(EventGroupHandle_t eg) { return xEventGroupGetBits(eg); }

EventBits_t xEventGroupWaitBits(EventGroupHandle_t eg, EventBits_t want, BaseType_t clearOnExit, BaseType_t waitForAll,
                                TickType_t ticks) {
    configASSERT(eg != nullptr && want != 0 && (want & ~kEventBitsMask) == 0);
    linuxrtos_thread* me = ticks ? self() : nullptr;
    std::unique_lock<std::mutex> l(eg->m);
    if (satisfied(eg->bits, want, waitForAll != pdFALSE)) {
        const EventBits_t got = eg->bits;
        if (clearOnExit) eg->bits &= ~want;
        return got;
    }
    if (ticks == 0) return eg->bits;
    EventWaiter w{want, waitForAll != pdFALSE, clearOnExit != pdFALSE, false, 0};
    eg->waiters.push_back(&w);
    struct Unlist {   // also when the wait ends this thread
        EventGroupDef_t* eg;
        EventWaiter* w;
        ~Unlist() {
            for (size_t i = 0; i < eg->waiters.size(); ++i) {
                if (eg->waiters[i] == w) {
                    eg->waiters.erase(eg->waiters.begin() + static_cast<long>(i));
                    break;
                }
            }
        }
    } unlist{eg, &w};
    waitOn(me, l, eg->cv, deadlineIn(ticks), [&] { return w.done; });
    return w.done ? w.result : eg->bits;
}

}  // extern "C"
