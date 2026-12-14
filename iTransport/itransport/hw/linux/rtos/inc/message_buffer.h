// FreeRTOS message buffers on Linux: whole messages, each taking its
// length plus 4 bytes of the capacity (a size_t on a 32-bit MCU), so a
// buffer holds what it holds on the MCU. A receive buffer too small for the
// next message gets nothing and the message stays.
#pragma once

#include "FreeRTOS.h"
#include "stream_buffer.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef StreamBufferHandle_t MessageBufferHandle_t;

MessageBufferHandle_t xMessageBufferCreate(size_t bytes);
void vMessageBufferDelete(MessageBufferHandle_t b);
size_t xMessageBufferSend(MessageBufferHandle_t b, const void* data, size_t len, TickType_t ticks);
size_t xMessageBufferSendFromISR(MessageBufferHandle_t b, const void* data, size_t len, BaseType_t* woken);
size_t xMessageBufferReceive(MessageBufferHandle_t b, void* buf, size_t cap, TickType_t ticks);
size_t xMessageBufferReceiveFromISR(MessageBufferHandle_t b, void* buf, size_t cap, BaseType_t* woken);
size_t xMessageBufferSpacesAvailable(MessageBufferHandle_t b);
size_t xMessageBufferNextLengthBytes(MessageBufferHandle_t b);
BaseType_t xMessageBufferIsEmpty(MessageBufferHandle_t b);
BaseType_t xMessageBufferReset(MessageBufferHandle_t b);

#ifdef __cplusplus
}
#endif
