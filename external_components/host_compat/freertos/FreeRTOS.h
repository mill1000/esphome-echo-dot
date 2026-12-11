#pragma once
// Host shim for the FreeRTOS API surface used by ESPHome's audio components
// (resampler, mixer, speaker_source). Backed by std:: threading primitives;
// provides just enough of the FreeRTOS API for the stock components to compile
// with only their USE_ESP32 include guards stripped.

#include <stddef.h>
#include <stdint.h>

// --- Types ---------------------------------------------------------------
typedef uint32_t TickType_t;
typedef uint32_t UBaseType_t;
typedef int32_t BaseType_t;
typedef void *TaskHandle_t;
typedef void (*TaskFunction_t)(void *);

// --- Constants -----------------------------------------------------------
// Number of "cores": the host shim has no core pinning; the count only feeds
// compile-time validation of task core selections (tskNO_AFFINITY passes).
#define portNUM_PROCESSORS 1
#define pdTRUE 1
#define pdFALSE 0
#define pdPASS pdTRUE
#define pdFAIL pdFALSE
#define tskNO_AFFINITY ((BaseType_t) - 1)

// --- Tick conversion (tick period == 1 ms, as on the ESP32 port) ---------
#define portTICK_PERIOD_MS 1
#define pdMS_TO_TICKS(x) ((TickType_t) (x))
#define portMAX_DELAY ((TickType_t) 0xFFFFFFFF)

#include "task.h"
#include "queue.h"
