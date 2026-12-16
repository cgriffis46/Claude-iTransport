# The Linux RTOS layer

FreeRTOS's API and CMSIS-RTOS2 (ARM's `cmsis_os2.h` V2.1.3, unchanged) on
pthreads, so the classes and drivers written for the MCUs (`hw/freertos`,
the `x*` drivers, `xGui`, xHttpServer, xMqttClient...) run unchanged on a
Raspberry Pi or any Linux machine. The Pi is meant to host the central
SCADA, pulling data off many MCU nodes; this layer is what lets it share
their code.

It is not FreeRTOS's kernel (FreeRTOS's own POSIX port runs one task at a
time on one core). Here each task is a real pthread, every object has its
own mutex and condition variable, and Linux runs threads on every core.

## Using it

Link the CMake target `linux_rtos` (itransport's CMakeLists, built on Linux
unless `-DITRANSPORT_BUILD_LINUX_RTOS=OFF`). Its include folder holds
`FreeRTOS.h`, `task.h`, `queue.h`, `semphr.h`, `stream_buffer.h`,
`message_buffer.h`, `event_groups.h`, `cmsis_os2.h` and `LinuxRtos.h` (what
the layer adds). Don't put a FreeRTOS kernel's headers on the path as well.

```cpp
int main() {
    linuxrtos_set_heap_size(256u << 20);   // optional: the heap's limit
    linuxrtos_stop_on_signals();           // SIGTERM/SIGINT end osKernelStart()
    osKernelInitialize();
    osThreadNew(appThread, nullptr, &attr);   // waits for the start, as on an MCU
    osKernelStart();                       // returns after a stop request
    return 0;
}
```

## What follows FreeRTOS (V10.5.1, the MCUs' version) and CMSIS

- Ticks: 1 ms of `CLOCK_MONOTONIC`, 32 bits, wrapping after 49.7 days as an
  MCU's do at 1 kHz. Waits use absolute deadlines, so the wrap doesn't
  shorten or lengthen them.
- Threads made after `osKernelInitialize()` wait for `osKernelStart()` (or
  `vTaskStartScheduler()`). A program that never initialises the kernel
  runs its threads at once (the host tests do).
- Queues copy fixed-size items into a ring allocated once. A queue receive,
  semaphore take or notification take blocks only when nothing is there.
- A mutex records its holder: a give by any other thread fails (FreeRTOS
  would assert). Recursive mutexes count their takes.
- Stream buffers: a send waits until all its bytes fit (at most the
  buffer's size), then on its timeout writes what fits. A receive returns at
  once if anything is there; on an empty buffer it waits for the trigger
  level, and at its timeout takes what there is. A reset is refused while a
  task waits on the buffer.
- Message buffers: each message costs its length plus 4 bytes (a `size_t`
  on a 32-bit MCU), so a buffer holds on the Pi exactly what it holds on
  the MCU. A receive buffer too small for the next message gets nothing.
- Event groups: 24 bits. A set wakes every waiter it satisfies and only
  then clears the bits they asked to clear. A wait returns the bits from
  before the clear, or the bits as they are at its timeout.
- CMSIS thread flags: 31 bits of their own in the thread (not the FreeRTOS
  notification), so they never mix with `ulTaskNotifyTake()`.
  `osFlagsErrorResource` for an unmet wait with no timeout,
  `osFlagsErrorTimeout` after one.
- CMSIS mutexes, semaphores and message queues are the FreeRTOS objects, as
  in CMSIS-FreeRTOS: `osErrorResource` for a failed try (timeout 0),
  `osErrorTimeout` after a wait. Message priorities are ignored (FIFO), as
  in CMSIS-FreeRTOS.
- CMSIS timers: one service thread runs every callback, one at a time. A
  periodic timer's next expiry is its last plus the period, so a late one
  catches up (FreeRTOS's `prvReloadTimer`). A timer deleted from its own
  callback is freed when the callback returns. Deleted from another thread
  while its callback runs, the delete waits for the callback.
- The heap: `pvPortMalloc()` is malloc behind a limit (64 MiB unless set),
  so `xPortGetFreeHeapSize()` and the minimum ever free mean what they mean
  on an MCU, and a leak shows. Freed blocks are zeroed, as
  `configHEAP_CLEAR_MEMORY_ON_FREE`. Read stream and message buffer data
  is zeroed too.

## What differs

- Priorities are kept and ignored: every thread is `SCHED_OTHER`. Code
  that relies on a higher-priority task preempting a lower one, or on two
  tasks never running at once, is wrong here (and on a dual-core MCU).
- "FromISR" calls are simply the non-blocking calls, from any thread.
  `portYIELD_FROM_ISR` does nothing.
- `taskENTER_CRITICAL()` is one recursive mutex for the process. It keeps
  out other critical sections, not other threads. `vTaskSuspendAll()` is
  the same mutex.
- Ending another thread (`vTaskDelete(h)`, `osThreadTerminate(id)`) takes
  effect at that thread's next blocking call into this layer: a thread
  can't be stopped safely anywhere else. It ends by `pthread_exit()`, which
  unwinds its stack, so C++ destructors and lock guards run. The calling
  thread ends at once. A handle is invalid once its thread has ended; a
  call with it returns an error (or, if its memory was reused for a new
  thread, reaches that one, as on FreeRTOS).
- Stacks: a pthread gets max(64 KiB, 4 x the size asked), and never less
  than glibc's `PTHREAD_STACK_MIN` (16 KiB on x86-64, 128 KiB on aarch64).
  Change it with `linuxrtos_set_stack_policy()`. `cb_mem` and `stack_mem`
  are not used. `osThreadGetStackSpace()` and
  `uxTaskGetStackHighWaterMark()` count the stack pages never touched
  (`mincore()`), in whole pages. Each new thread drops the pages below its
  start (glibc reuses ended threads' stacks), so the figure is its own.
- `osKernelStart()` and `vTaskStartScheduler()` return, with `osOK`, after
  `linuxrtos_request_stop()` (safe in a signal handler), so a systemd
  service can shut down. On an MCU they never return.
- Joinable threads (`osThreadJoinable`) are refused, as CMSIS-FreeRTOS
  doesn't offer them either. FreeRTOS software timers, CMSIS event flags
  and memory pools aren't there: they fail to link.
- A task function that returns just ends (FreeRTOS would assert).

## Tests

- `linux_rtos_test` (276 checks), and `linux_rtos_tsan_test`, the same
  under ThreadSanitizer. 12 deliberate breaks tried: 11 caught, and the
  12th (no message length) didn't compile.
- iNetTransport's `xNet_test_linux`, `xMqtt_test_linux`,
  `xHttpClient_test_linux` and `SocketNetDevice_test_linux` build the xNet
  classes on this layer instead of `test/stub`. They pass, also under TSan.
- Cross-compiled for aarch64 (Ubuntu's `g++-aarch64-linux-gnu` 13.2) and
  run under `qemu-aarch64`: the layer's test and those four pass.
- Not run on a Raspberry Pi yet.
