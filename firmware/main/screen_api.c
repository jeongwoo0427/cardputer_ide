/*
 * The WebIDE's Screen view: the Cardputer's screen in the browser, and keys from it.
 *   GET    /screen?since=N   rows changed after change counter N (0: all). Starts the
 *                            mirror (pf_ui) if it is off; waits up to 0.1 s for a change.
 *          Reply (binary, little-endian):
 *            "CIDS" u32 seq  u16 width  u16 height  u8 format (1 RGB565 BE, 2 RGB332)  u8 0
 *            then runs: u16 first_row  u16 rows  pixels (rows x width x 2 or 1 bytes)
 *            ending with u16 0xFFFF
 *   POST   /screen/key       {"key": 97 | "Enter" | ..., "mods": n}   one key press
 *   DELETE /screen           stop the mirror (it also stops 10 s after the last GET)
 */
#include <stdlib.h>
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "cJSON.h"
#include "esp_http_server.h"
#include "esp_timer.h"
#include "pf_board.h"
#include "pf_kbd.h"
#include "pf_net.h"
#include "pf_ui.h"
#include "device_api.h"

static int64_t s_last_get;

static void idle_check(void)
{
    if (pf_ui_mirror_format() && esp_timer_get_time() - s_last_get > 10 * 1000000LL) {
        pf_ui_mirror_stop();
    }
}

static esp_err_t h_screen(httpd_req_t *req)
{
    if (!pf_http_authorized(req)) {
        return ESP_OK;
    }
    static bool poll_added;
    if (!poll_added) {
        pf_board_add_poll(idle_check, 2000);
        poll_added = true;
    }
    s_last_get = esp_timer_get_time();
    if (req->method == HTTP_DELETE) {
        pf_ui_mirror_stop();
        httpd_resp_set_type(req, "application/json");
        return httpd_resp_sendstr(req, "{\"ok\":true}");
    }
    char q[48] = "", v[16];
    uint32_t since = 0;
    if (httpd_req_get_url_query_str(req, q, sizeof(q)) == ESP_OK &&
        httpd_query_key_value(q, "since", v, sizeof(v)) == ESP_OK) {
        since = strtoul(v, NULL, 10);
    }
    if (!pf_ui_mirror_format()) {
        if (!pf_ui_mirror_start()) {
            httpd_resp_set_status(req, "503 Service Unavailable");
            return httpd_resp_sendstr(req, "not enough memory for the screen view");
        }
        since = 0;
        pf_kbd_inject(PF_KEY_REDRAW, 0);       /* the UI draws itself again: a full first frame */
        vTaskDelay(pdMS_TO_TICKS(150));
    }
    /* wait a little for something new; short, because the server answers one request at a time */
    for (int i = 0; i < 5 && since && pf_ui_mirror_seq() <= since; i++) {
        vTaskDelay(pdMS_TO_TICKS(20));
    }
    const uint8_t *data = pf_ui_mirror_data();
    int fmt = pf_ui_mirror_format();
    if (!data || !fmt) {
        httpd_resp_set_status(req, "503 Service Unavailable");
        return httpd_resp_sendstr(req, "screen view stopped");
    }
    uint32_t seq = pf_ui_mirror_seq();
    int bpp = fmt == 1 ? 2 : 1;
    httpd_resp_set_type(req, "application/octet-stream");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    uint8_t hdr[14] = {'C', 'I', 'D', 'S', seq, seq >> 8, seq >> 16, seq >> 24, PF_UI_W & 0xFF, PF_UI_W >> 8,
                       PF_UI_H & 0xFF, PF_UI_H >> 8, (uint8_t)fmt, 0};
    esp_err_t err = httpd_resp_send_chunk(req, (const char *)hdr, sizeof(hdr));
    int y = 0, n;
    while (err == ESP_OK && (y = pf_ui_mirror_rows(since, y, &n)) >= 0) {
        uint8_t run[4] = {y & 0xFF, y >> 8, n & 0xFF, n >> 8};
        err = httpd_resp_send_chunk(req, (const char *)run, 4);
        /* send in slices of up to 8 rows (the http task's stack is small) */
        for (int r = 0; r < n && err == ESP_OK; r += 8) {
            int k = n - r < 8 ? n - r : 8;
            err = httpd_resp_send_chunk(req, (const char *)data + (size_t)(y + r) * PF_UI_W * bpp, (size_t)k * PF_UI_W * bpp);
        }
        y += n;
    }
    if (err == ESP_OK) {
        uint8_t end[2] = {0xFF, 0xFF};
        err = httpd_resp_send_chunk(req, (const char *)end, 2);
    }
    httpd_resp_send_chunk(req, NULL, 0);
    return err;
}

static const struct {
    const char *name;
    uint16_t key;
} NAMED[] = {
    {"Enter", PF_KEY_ENTER}, {"Escape", PF_KEY_ESC}, {"Backspace", PF_KEY_BACKSPACE}, {"Tab", PF_KEY_TAB},
    {"Delete", PF_KEY_DELETE}, {"ArrowUp", PF_KEY_UP}, {"ArrowDown", PF_KEY_DOWN}, {"ArrowLeft", PF_KEY_LEFT},
    {"ArrowRight", PF_KEY_RIGHT}, {"G0", PF_KEY_G0},
};

static esp_err_t h_key(httpd_req_t *req)
{
    if (!pf_http_authorized(req)) {
        return ESP_OK;
    }
    char body[96];
    int len = req->content_len < (int)sizeof(body) - 1 ? req->content_len : (int)sizeof(body) - 1;
    int got = len > 0 ? httpd_req_recv(req, body, len) : 0;
    body[got > 0 ? got : 0] = 0;
    cJSON *j = cJSON_Parse(body);
    const cJSON *k = cJSON_GetObjectItem(j, "key"), *m = cJSON_GetObjectItem(j, "mods");
    uint16_t key = 0;
    if (cJSON_IsNumber(k) && k->valueint > 0 && k->valueint < 0x7F) {
        key = (uint16_t)k->valueint;
    } else if (cJSON_IsString(k)) {
        for (size_t i = 0; i < sizeof(NAMED) / sizeof(NAMED[0]); i++) {
            if (!strcmp(NAMED[i].name, k->valuestring)) {
                key = NAMED[i].key;
            }
        }
        if (!key && strlen(k->valuestring) >= 2 && k->valuestring[0] == 'F') {
            int f = atoi(k->valuestring + 1);
            if (f >= 1 && f <= 12) {
                key = PF_KEY_F1 + f - 1;
            }
        }
    }
    uint8_t mods = cJSON_IsNumber(m) ? (uint8_t)m->valueint : 0;
    cJSON_Delete(j);
    bool ok = key && pf_kbd_inject(key, mods);
    httpd_resp_set_type(req, "application/json");
    return httpd_resp_sendstr(req, ok ? "{\"ok\":true}" : "{\"ok\":false}");
}

void screen_api_register(httpd_handle_t srv)
{
    const httpd_uri_t uris[] = {
        {.uri = "/screen",     .method = HTTP_GET,    .handler = h_screen},
        {.uri = "/screen",     .method = HTTP_DELETE, .handler = h_screen},
        {.uri = "/screen/key", .method = HTTP_POST,   .handler = h_key},
    };
    for (size_t i = 0; i < sizeof(uris) / sizeof(uris[0]); i++) {
        httpd_register_uri_handler(srv, &uris[i]);
    }
}
