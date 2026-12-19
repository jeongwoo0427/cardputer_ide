/*
 * Device settings for the web IDE's Settings dialog.
 *   GET  /device            {"brightness","dim_brightness","dim_after","off_after","sleep_after",
 *                            "net_mode","usb_mode","usb_mode_now","password_set","host","version",
 *                            "battery","charging","usb_power"}
 *   PUT  /device            same keys, any subset (JSON body)
 *   POST /device/preview    {"brightness": n}  show for a moment, not saved
 *   POST /device/password   {"password": "..."}  "" removes it (sessions end)
 *   POST /device/sleep      deep sleep now
 *   GET  /coredump          last crash dump (ELF core, for esp-coredump); ?summary=1 JSON
 *   DELETE /coredump        erase it
 * Wi-Fi itself is /wifi/status|scan|join|forget (pf_web.c).
 */
#include <stdlib.h>
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "cJSON.h"
#include "esp_app_desc.h"
#include "esp_http_server.h"
#include "esp_core_dump.h"
#include "esp_flash.h"
#include "esp_partition.h"
#include "pf_board.h"
#include "pf_net.h"
#include "pf_usb.h"
#include "device_api.h"

static esp_err_t send_json(httpd_req_t *req, const char *status, cJSON *j)
{
    char *txt = cJSON_PrintUnformatted(j);
    if (status) {
        httpd_resp_set_status(req, status);
    }
    httpd_resp_set_type(req, "application/json");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    esp_err_t err = httpd_resp_sendstr(req, txt ? txt : "{}");
    cJSON_free(txt);
    cJSON_Delete(j);
    return err;
}

static esp_err_t send_err(httpd_req_t *req, const char *status, const char *msg)
{
    cJSON *j = cJSON_CreateObject();
    cJSON_AddStringToObject(j, "error", msg);
    return send_json(req, status, j);
}

static cJSON *read_json(httpd_req_t *req)
{
    if (req->content_len <= 0 || req->content_len > 2048) {
        return NULL;
    }
    char *buf = malloc(req->content_len + 1);
    if (!buf) {
        return NULL;
    }
    size_t got = 0;
    while (got < req->content_len) {
        int n = httpd_req_recv(req, buf + got, req->content_len - got);
        if (n == HTTPD_SOCK_ERR_TIMEOUT) {
            continue;
        }
        if (n <= 0) {
            free(buf);
            return NULL;
        }
        got += n;
    }
    buf[got] = '\0';
    cJSON *j = cJSON_Parse(buf);
    free(buf);
    return j;
}

static cJSON *settings_json(void)
{
    pf_power_cfg_t pc;
    pf_power_get(&pc);
    pf_net_status_t net;
    pf_net_get_status(&net);
    pf_usb_status_t usb;
    pf_usb_get_status(&usb);
    pf_battery_t bat;
    pf_board_battery(&bat);
    cJSON *j = cJSON_CreateObject();
    cJSON_AddNumberToObject(j, "brightness", pc.bright);
    cJSON_AddNumberToObject(j, "dim_brightness", pc.dim_bright);
    cJSON_AddNumberToObject(j, "dim_after", pc.t_dim);
    cJSON_AddNumberToObject(j, "off_after", pc.t_off);
    cJSON_AddNumberToObject(j, "sleep_after", pc.t_sleep);
    cJSON_AddStringToObject(j, "net_mode", pf_net_mode_name(net.mode));
    cJSON_AddStringToObject(j, "hotspot_ssid", net.ap_ssid);
    cJSON_AddStringToObject(j, "usb_mode", usb.saved == PF_USB_NETWORK ? "network" : "serial");
    cJSON_AddStringToObject(j, "usb_mode_now", usb.mode == PF_USB_NETWORK ? "network" : "serial");
    cJSON_AddBoolToObject(j, "usb_link", usb.link_up);
    cJSON_AddBoolToObject(j, "password_set", pf_auth_required());
    cJSON_AddStringToObject(j, "host", net.host);
    cJSON_AddStringToObject(j, "version", esp_app_get_description()->version);
    cJSON_AddNumberToObject(j, "battery", bat.present ? bat.pct : -1);
    cJSON_AddNumberToObject(j, "battery_mv", bat.mv);
    cJSON_AddBoolToObject(j, "charging", bat.charging);
    cJSON_AddBoolToObject(j, "usb_power", bat.usb);
    return j;
}

static int num(const cJSON *j, const char *k, int def, int lo, int hi)
{
    const cJSON *v = cJSON_GetObjectItem(j, k);
    if (!cJSON_IsNumber(v)) {
        return def;
    }
    int x = (int)v->valuedouble;
    return x < lo ? lo : x > hi ? hi : x;
}

static esp_err_t h_device(httpd_req_t *req)
{
    if (!pf_http_authorized(req)) {
        return ESP_OK;
    }
    if (req->method == HTTP_PUT) {
        cJSON *in = read_json(req);
        if (!in) {
            return send_err(req, "400 Bad Request", "JSON body expected");
        }
        pf_power_cfg_t pc;
        pf_power_get(&pc);
        pc.bright = num(in, "brightness", pc.bright, 5, 100);
        pc.dim_bright = num(in, "dim_brightness", pc.dim_bright, 1, 100);
        pc.t_dim = num(in, "dim_after", pc.t_dim, 0, 65535);
        pc.t_off = num(in, "off_after", pc.t_off, 0, 65535);
        pc.t_sleep = num(in, "sleep_after", pc.t_sleep, 0, 65535);
        pf_power_set(&pc);
        const cJSON *nm = cJSON_GetObjectItem(in, "net_mode");
        if (cJSON_IsString(nm)) {
            const char *v = nm->valuestring;
            pf_net_set_mode(strcmp(v, "off") == 0 ? PF_NET_MODE_OFF :
                            strcmp(v, "hotspot") == 0 ? PF_NET_MODE_HOTSPOT : PF_NET_MODE_WIFI);
        }
        const cJSON *um = cJSON_GetObjectItem(in, "usb_mode");
        if (cJSON_IsString(um)) {
            pf_usb_set_mode(strcmp(um->valuestring, "serial") == 0 ? PF_USB_SERIAL : PF_USB_NETWORK);
        }
        cJSON_Delete(in);
    }
    return send_json(req, NULL, settings_json());
}

static esp_err_t h_preview(httpd_req_t *req)
{
    if (!pf_http_authorized(req)) {
        return ESP_OK;
    }
    cJSON *in = read_json(req);
    if (in) {
        pf_power_preview(num(in, "brightness", 80, 1, 100));
        cJSON_Delete(in);
    }
    return send_json(req, NULL, cJSON_CreateObject());
}

static esp_err_t h_password(httpd_req_t *req)
{
    if (!pf_http_authorized(req)) {
        return ESP_OK;
    }
    cJSON *in = read_json(req);
    const cJSON *pw = in ? cJSON_GetObjectItem(in, "password") : NULL;
    if (!cJSON_IsString(pw)) {
        cJSON_Delete(in);
        return send_err(req, "400 Bad Request", "password expected");
    }
    size_t n = strlen(pw->valuestring);
    if (n && (n < 4 || n > 64)) {
        cJSON_Delete(in);
        return send_err(req, "400 Bad Request", "4-64 characters");
    }
    esp_err_t err = pf_auth_set_password(n ? pw->valuestring : NULL);
    cJSON_Delete(in);
    if (err != ESP_OK) {
        return send_err(req, "500 Internal Server Error", "could not save");
    }
    return send_json(req, NULL, settings_json());
}

static esp_err_t h_sleep(httpd_req_t *req)
{
    if (!pf_http_authorized(req)) {
        return ESP_OK;
    }
    pf_power_sleep_now();
    cJSON *j = cJSON_CreateObject();
    cJSON_AddBoolToObject(j, "ok", true);
    return send_json(req, NULL, j);
}

static esp_err_t h_coredump(httpd_req_t *req)
{
    if (!pf_http_authorized(req)) {
        return ESP_OK;
    }
    if (req->method == HTTP_DELETE) {
        esp_core_dump_image_erase();
        cJSON *j = cJSON_CreateObject();
        cJSON_AddBoolToObject(j, "ok", true);
        return send_json(req, NULL, j);
    }
    size_t addr = 0, size = 0;
    bool have = esp_core_dump_image_get(&addr, &size) == ESP_OK && size > 0;
    char q[32] = "";
    httpd_req_get_url_query_str(req, q, sizeof(q));
    if (strstr(q, "summary")) {
        cJSON *j = cJSON_CreateObject();
        cJSON_AddBoolToObject(j, "present", have);
        cJSON_AddNumberToObject(j, "size", have ? size : 0);
        esp_core_dump_summary_t *s = calloc(1, sizeof(*s));
        if (have && s && esp_core_dump_get_summary(s) == ESP_OK) {
            char pc[12];
            cJSON_AddStringToObject(j, "task", s->exc_task);
            snprintf(pc, sizeof(pc), "0x%08lx", (unsigned long)s->exc_pc);
            cJSON_AddStringToObject(j, "pc", pc);
            cJSON *bt = cJSON_AddArrayToObject(j, "backtrace");
            for (uint32_t i = 0; i < s->exc_bt_info.depth && i < 16; i++) {
                snprintf(pc, sizeof(pc), "0x%08lx", (unsigned long)s->exc_bt_info.bt[i]);
                cJSON_AddItemToArray(bt, cJSON_CreateString(pc));
            }
            cJSON_AddBoolToObject(j, "bt_corrupted", s->exc_bt_info.corrupted);
            snprintf(pc, sizeof(pc), "%lu", (unsigned long)s->ex_info.exc_cause);
            cJSON_AddStringToObject(j, "cause", pc);
        }
        free(s);
        return send_json(req, NULL, j);
    }
    if (!have) {
        return send_err(req, "404 Not Found", "no crash dump");
    }
    httpd_resp_set_type(req, "application/octet-stream");
    httpd_resp_set_hdr(req, "Content-Disposition", "attachment; filename=\"coredump.elf\"");
    uint8_t *buf = malloc(2048);
    if (!buf) {
        return send_err(req, "500 Internal Server Error", "no memory");
    }
    esp_err_t err = ESP_OK;
    for (size_t off = 0; off < size && err == ESP_OK; off += 2048) {
        size_t n = size - off < 2048 ? size - off : 2048;
        err = esp_flash_read(NULL, buf, addr + off, n);
        if (err == ESP_OK) {
            err = httpd_resp_send_chunk(req, (const char *)buf, n);
        }
    }
    free(buf);
    httpd_resp_send_chunk(req, NULL, 0);
    return err;
}

void device_api_register(httpd_handle_t srv)
{
    const httpd_uri_t uris[] = {
        {.uri = "/device",          .method = HTTP_GET,  .handler = h_device},
        {.uri = "/device",          .method = HTTP_PUT,  .handler = h_device},
        {.uri = "/device/preview",  .method = HTTP_POST, .handler = h_preview},
        {.uri = "/device/password", .method = HTTP_POST, .handler = h_password},
        {.uri = "/device/sleep",    .method = HTTP_POST, .handler = h_sleep},
        {.uri = "/coredump",        .method = HTTP_GET,  .handler = h_coredump},
        {.uri = "/coredump",        .method = HTTP_DELETE, .handler = h_coredump},
    };
    for (size_t i = 0; i < sizeof(uris) / sizeof(uris[0]); i++) {
        httpd_register_uri_handler(srv, &uris[i]);
    }
}
