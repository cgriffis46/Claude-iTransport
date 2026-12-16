// FreeRTOS stream buffers on Linux, with V10.5.1's rules: one writer and
// one reader; a send waits until all its bytes fit (at most the buffer's
// size), then on a timeout writes what fits; a receive returns at once if
// anything is there, else waits until the trigger level is reached (or the
// timeout, then takes what there is). A reset is refused while a task is
// waiting on the buffer. Message buffers (message_buffer.h) are stream
// buffers too.
#pragma once

#include "FreeRTOS.h"

#ifdef __cplusplus
extern "C" {
#endif

struct StreamBufferDef_t;
typedef struct StreamBufferDef_t* StreamBufferHandle_t;

StreamBufferHandle_t xStreamBufferCreate(size_t bytes, size_t triggerLevel);
void vStreamBufferDelete(StreamBufferHandle_t b);
size_t xStreamBufferSend(StreamBufferHandle_t b, const void* data, size_t len, TickType_t ticks);
size_t xStreamBufferSendFromISR(StreamBufferHandle_t b, const void* data, size_t len, BaseType_t* woken);
size_t xStreamBufferReceive(StreamBufferHandle_t b, void* buf, size_t len, TickType_t ticks);
size_t xStreamBufferReceiveFromISR(StreamBufferHandle_t b, void* buf, size_t len, BaseType_t* woken);
size_t xStreamBufferBytesAvailable(StreamBufferHandle_t b);
size_t xStreamBufferSpacesAvailable(StreamBufferHandle_t b);
BaseType_t xStreamBufferIsEmpty(StreamBufferHandle_t b);
BaseType_t xStreamBufferIsFull(StreamBufferHandle_t b);
BaseType_t xStreamBufferReset(StreamBufferHandle_t b);
BaseType_t xStreamBufferSetTriggerLevel(StreamBufferHandle_t b, size_t triggerLevel);

#ifdef __cplusplus
}
#endif
