#pragma once
#include "FreeRTOS.h"

/** Sleep for a number of ticks: vTaskDelay(pdMS_TO_TICKS(500)) waits half a second.
 *  The rest of the system keeps running meanwhile. */
void       vTaskDelay(const TickType_t xTicksToDelay);
/** Ticks since boot (milliseconds on the Cardputer). */
TickType_t xTaskGetTickCount(void);
