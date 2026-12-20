/* CardputerIDE SDK — ESP-IDF esp_log.h: ESP_LOGE/W/I/D/V print "L (ms) TAG: message".
 * Logs go to the IDE's Output panel. Debug and verbose levels are printed too. */
#pragma once
#include <stdio.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

/** Milliseconds since boot, as shown in front of every log line. */
static inline unsigned long esp_log_timestamp(void) { return (unsigned long)xTaskGetTickCount(); }

#define ESP_LOG_LINE_(letter, tag, format, ...) \
    printf(letter " (%lu) %s: " format "\n", esp_log_timestamp(), tag, ##__VA_ARGS__)
/** Error: something failed. */
#define ESP_LOGE(tag, format, ...) ESP_LOG_LINE_("E", tag, format, ##__VA_ARGS__)
/** Warning: something unusual that the app can live with. */
#define ESP_LOGW(tag, format, ...) ESP_LOG_LINE_("W", tag, format, ##__VA_ARGS__)
/** Information: what the app is doing. */
#define ESP_LOGI(tag, format, ...) ESP_LOG_LINE_("I", tag, format, ##__VA_ARGS__)
/** Debug detail. */
#define ESP_LOGD(tag, format, ...) ESP_LOG_LINE_("D", tag, format, ##__VA_ARGS__)
/** Very detailed debug output. */
#define ESP_LOGV(tag, format, ...) ESP_LOG_LINE_("V", tag, format, ##__VA_ARGS__)
