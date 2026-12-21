/*
 * Tutorial 13 - The web: HTTP and HTTPS requests (C)
 *
 * What you learn
 *   - esp_http_client: ESP-IDF's HTTP client, the same calls as on any ESP32
 *   - a request in steps: open -> fetch the reply headers -> read the body -> clean up
 *   - HTTPS: certificates checked against ESP-IDF's certificate bundle
 *   - finding a value in a JSON reply with plain C string functions
 *
 * The Cardputer needs Wi-Fi for this: Network > Wi-Fi > join a network first.
 *
 * This asks the CardputerIDE update server which version is the newest (the same file
 * Settings > Check for updates reads) and shows it.
 *
 * Sending data: set .method = HTTP_METHOD_POST, a Content-Type header, then
 * esp_http_client_open(c, len) and esp_http_client_write(c, body, len).
 *
 * Same lesson in Python: tutorials/13_web_py
 */
#include <stdio.h>
#include <string.h>
#include "bsp/esp-bsp.h"
#include "esp_crt_bundle.h"
#include "esp_http_client.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#define URL "https://jeongwoo0427.github.io/cardputer_ide/latest/manifest.json"

static char body[1024];        /* the first 1 KB of the reply is enough here */

/* "version": "0.12.5"  ->  0.12.5 */
static int find_string(const char *json, const char *key, char *out, int max)
{
    char pattern[32];
    snprintf(pattern, sizeof pattern, "\"%s\"", key);
    const char *p = strstr(json, pattern);
    if (!p) return 0;
    p = strchr(p + strlen(pattern), '"');          /* the opening quote of the value */
    if (!p) return 0;
    p++;
    int n = 0;
    while (*p && *p != '"' && n < max - 1) out[n++] = *p++;
    out[n] = '\0';
    return n;
}

int main(void)
{
    esp_lcd_panel_handle_t panel;
    bsp_display_new(NULL, &panel, NULL);
    uint16_t bg = BSP_RGB565(16, 18, 26);
    bsp_display_fill_rect(0, 0, 240, 135, bg);
    bsp_display_text(8, 8, "Asking the update server...", BSP_RGB565(150, 155, 170), bg, 0);

    /* 1. a client for the address */
    esp_http_client_config_t cfg = {
        .url = URL,
        .crt_bundle_attach = esp_crt_bundle_attach,     /* HTTPS */
        .timeout_ms = 10000,
    };
    esp_http_client_handle_t c = esp_http_client_init(&cfg);

    /* 2. connect and send the request (0 = no body to send) */
    esp_err_t err = esp_http_client_open(c, 0);
    if (err != ESP_OK) {
        printf("can't connect: %s (is Wi-Fi connected?)\n", esp_err_to_name(err));
        bsp_display_text(8, 40, "No connection: join Wi-Fi first", BSP_RGB565(255, 105, 95), bg, 0);
        esp_http_client_cleanup(c);
        vTaskDelay(pdMS_TO_TICKS(3000));
        return 1;
    }

    /* 3. the reply: status and length first, then the body */
    int64_t len = esp_http_client_fetch_headers(c);
    int status = esp_http_client_get_status_code(c);
    int n = esp_http_client_read_response(c, body, sizeof body - 1);
    body[n > 0 ? n : 0] = '\0';
    esp_http_client_cleanup(c);                         /* 4. done with the connection */
    printf("status %d, length %lld, read %d bytes\n", status, (long long)len, n);

    /* 5. the value we want */
    char version[16];
    if (status == 200 && find_string(body, "version", version, sizeof version)) {
        printf("newest CardputerIDE: %s\n", version);
        bsp_display_text(8, 40, "Newest CardputerIDE:", BSP_RGB565(230, 230, 230), bg, 0);
        bsp_display_text(8, 62, version, BSP_RGB565(255, 140, 40), bg, 1);
    } else {
        bsp_display_text(8, 40, "Unexpected reply", BSP_RGB565(255, 105, 95), bg, 0);
    }
    vTaskDelay(pdMS_TO_TICKS(4000));
    return 0;
}
