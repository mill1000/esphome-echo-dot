#pragma once
// Host shim for the FreeRTOS ringbuf API used by ESPHome's ring_buffer / audio
// components. A zero-copy byte ring: xRingbufferReceiveUpTo() hands out a
// contiguous view into the backing storage (bounded at the wrap point) and
// vRingbufferReturnItem() releases it. Backed by a std::mutex/condition_variable
// owned by a heap impl, reachable through the static structure.

#include "FreeRTOS.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct StaticRingbuffer_t *RingbufHandle_t;

// The static structure is an opaque handle; the implementation (freertos_ringbuf.cpp)
// heap-allocates its state and returns this structure as the handle.
typedef struct StaticRingbuffer_t {
  void *impl;
} StaticRingbuffer_t;

#define RINGBUF_TYPE_BYTEBUF 0

RingbufHandle_t xRingbufferCreateStatic(size_t xBufferSizeInBytes, BaseType_t xRingBufferSizeInBytes,
                                        uint8_t *pucStorageByteArea, StaticRingbuffer_t *pxStaticRingBuffer);
BaseType_t xRingbufferSend(RingbufHandle_t xRingbufHandle, const void *pvItemToQueue, size_t xDataSizeBytes,
                           TickType_t xBlockTimeForNoSpace);
void *xRingbufferReceiveUpTo(RingbufHandle_t xRingbufHandle, size_t *pxDataSizeBytes, TickType_t xBlockTimeForNoData,
                             size_t xMaxDataSizeBytesToReceive);
void vRingbufferReturnItem(RingbufHandle_t xRingbufHandle, const void *pvReturnedItem);
void vRingbufferDelete(RingbufHandle_t xRingbufHandle);
BaseType_t xRingbufferGetCurFreeSize(RingbufHandle_t xRingbufHandle);
void vRingbufferGetInfo(RingbufHandle_t xRingbufHandle, size_t *puxBufferSizeInBytes, size_t *puxFreeSizeInBytes,
                        UBaseType_t *puxItemsWaiting, size_t *puxSizeOfItem, UBaseType_t *puxNumberOfBytesWaiting);

#ifdef __cplusplus
}
#endif
