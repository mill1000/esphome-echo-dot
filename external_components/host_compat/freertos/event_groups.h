#pragma once
#include "FreeRTOS.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef void *EventGroupHandle_t;

EventGroupHandle_t xEventGroupCreate(void);
uint32_t xEventGroupGetBits(EventGroupHandle_t xEventGroup);
uint32_t xEventGroupSetBits(EventGroupHandle_t xEventGroup, uint32_t xBitsToSet);
uint32_t xEventGroupClearBits(EventGroupHandle_t xEventGroup, uint32_t xBitsToClear);

#ifdef __cplusplus
}
#endif
