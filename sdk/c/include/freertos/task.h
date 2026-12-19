#pragma once
#include "FreeRTOS.h"

void       vTaskDelay(const TickType_t xTicksToDelay);
TickType_t xTaskGetTickCount(void);
