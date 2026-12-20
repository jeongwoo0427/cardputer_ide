/* CardputerIDE SDK — FreeRTOS basics (platform tick rate is 1000 Hz) */
#pragma once
#include <stdint.h>

/** A time in ticks (1 tick = 1 ms on the Cardputer). */
typedef uint32_t TickType_t;
typedef int      BaseType_t;
typedef unsigned UBaseType_t;

/** Ticks a second. */
#define configTICK_RATE_HZ 1000
/** Milliseconds a tick. */
#define portTICK_PERIOD_MS (1000 / configTICK_RATE_HZ)
/** Milliseconds -> ticks, for vTaskDelay() and timeouts. */
#define pdMS_TO_TICKS(xTimeInMs) ((TickType_t)(((TickType_t)(xTimeInMs) * (TickType_t)configTICK_RATE_HZ) / (TickType_t)1000U))
#define pdTRUE  1
#define pdFALSE 0
#define pdPASS  pdTRUE
