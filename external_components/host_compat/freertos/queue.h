#pragma once
// Host compat: FreeRTOS queue API. Declarations only — kept C-compatible so
// FreeRTOS.h can pull it in (FreeRTOS.h is force-included into every translation
// unit, including C ones, which have no C++ standard headers). The
// std::mutex/std::deque-backed implementation lives in freertos_queue.cpp.

#include "FreeRTOS.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef void *QueueHandle_t;

QueueHandle_t xQueueCreate(UBaseType_t uxQueueLength, UBaseType_t uxItemSize);
void xQueueReset(QueueHandle_t xQueue);
BaseType_t xQueueSend(QueueHandle_t xQueue, const void *pvItemToQueue, TickType_t xTicksToWait);
BaseType_t xQueuePeek(QueueHandle_t xQueue, void *pvBuffer, TickType_t xTicksToWait);
BaseType_t xQueueReceive(QueueHandle_t xQueue, void *pvBuffer, TickType_t xTicksToWait);
void vQueueDelete(QueueHandle_t xQueue);

#ifdef __cplusplus
}
#endif
