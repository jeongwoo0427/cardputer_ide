/*
 * The Python REPL for the WebIDE's PYTHON panel. The transcript is the app output in
 * GET /log, like a run's; the Cardputer shows the same terminal (ui_python.c).
 *   GET    /repl                {"active", "idle"}   idle = waiting at the prompt
 *   POST   /repl                start it (409 if another app runs)  -> {"run_id"}
 *   POST   /repl/line           body: one or more lines, sent in order
 *   POST   /repl/complete       body: the line up to the cursor -> {"insert", "list": [...]}
 *   POST   /repl/interrupt      Ctrl+C
 *   DELETE /repl                stop it
 */
#include <stdlib.h>
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "cJSON.h"
#include "esp_http_server.h"
#include "pf_net.h"
#include "pf_python.h"
#include "pf_runner.h"
#include "device_api.h"

#define BODY_MAX 4096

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

static char *read_body(httpd_req_t *req)
{
    int len = req->content_len < BODY_MAX ? req->content_len : BODY_MAX;
    char *b = malloc(len + 1);
    if (!b) {
        return NULL;
    }
    int got = 0;
    while (got < len) {
        int r = httpd_req_recv(req, b + got, len - got);
        if (r <= 0) {
            break;
        }
        got += r;
    }
    b[got] = 0;
    return b;
}

static bool repl_running(void)
{
    pf_runner_status_t st;
    pf_runner_get_status(&st);
    return st.state == PF_RUN_RUNNING && !strcmp(st.app, PF_REPL_APP);
}

static esp_err_t h_repl(httpd_req_t *req)
{
    if (!pf_http_authorized(req)) {
        return ESP_OK;
    }
    if (req->method == HTTP_GET) {
        cJSON *j = cJSON_CreateObject();
        cJSON_AddBoolToObject(j, "active", repl_running() && pf_python_repl_active());
        cJSON_AddBoolToObject(j, "idle", pf_python_repl_idle());
        return send_json(req, NULL, j);
    }
    if (req->method == HTTP_DELETE) {
        if (repl_running()) {
            pf_runner_request_stop();
        }
        return send_json(req, NULL, cJSON_CreateObject());
    }
    /* POST /repl: start */
    cJSON *j = cJSON_CreateObject();
    if (repl_running()) {
        return send_json(req, NULL, j);
    }
    uint32_t id;
    esp_err_t err = pf_runner_submit_repl(&id);
    if (err == ESP_ERR_INVALID_STATE) {
        cJSON_AddStringToObject(j, "error", "another app is running");
        return send_json(req, "409 Conflict", j);
    }
    if (err != ESP_OK) {
        cJSON_AddStringToObject(j, "error", "Python did not start (memory)");
        return send_json(req, "503 Service Unavailable", j);
    }
    for (int i = 0; i < 100 && !pf_python_repl_active(); i++) {
        vTaskDelay(pdMS_TO_TICKS(20));
    }
    cJSON_AddNumberToObject(j, "run_id", id);
    return send_json(req, NULL, j);
}

static esp_err_t h_repl_do(httpd_req_t *req)
{
    if (!pf_http_authorized(req)) {
        return ESP_OK;
    }
    const char *what = req->uri + strlen("/repl/");
    cJSON *j = cJSON_CreateObject();
    if (!pf_python_repl_active()) {
        cJSON_AddStringToObject(j, "error", "the REPL is not running");
        return send_json(req, "409 Conflict", j);
    }
    if (!strncmp(what, "interrupt", 9)) {
        pf_python_repl_interrupt();
        return send_json(req, NULL, j);
    }
    char *body = read_body(req);
    if (!body) {
        cJSON_AddStringToObject(j, "error", "no memory");
        return send_json(req, "500 Internal Server Error", j);
    }
    esp_err_t ret;
    if (!strncmp(what, "line", 4)) {
        bool ok = true;
        /* every line in order; strtok_r would skip empty lines, which end blocks */
        for (char *p = body; ok && p;) {
            char *nl = strchr(p, '\n');
            if (nl) {
                *nl = 0;
            }
            size_t n = strlen(p);
            if (n && p[n - 1] == '\r') {
                p[n - 1] = 0;
            }
            ok = pf_python_repl_input(p);
            p = nl ? nl + 1 : NULL;
            if (p && !*p) {
                p = NULL;               /* a final newline is not one more line */
            }
        }
        cJSON_AddBoolToObject(j, "ok", ok);
        ret = send_json(req, ok ? NULL : "503 Service Unavailable", j);
    } else if (!strncmp(what, "complete", 8)) {
        char out[512];
        if (pf_python_repl_complete(body, out, sizeof(out))) {
            char *list = strchr(out, '\n');
            if (list) {
                *list++ = 0;
            }
            cJSON_AddStringToObject(j, "insert", out);
            cJSON *arr = cJSON_AddArrayToObject(j, "list");
            for (char *w = list; w && *w;) {
                char *sp = strchr(w, ' ');
                if (sp) {
                    *sp = 0;
                }
                cJSON_AddItemToArray(arr, cJSON_CreateString(w));
                w = sp ? sp + 1 : NULL;
            }
            ret = send_json(req, NULL, j);
        } else {
            cJSON_AddStringToObject(j, "error", "busy");
            ret = send_json(req, "409 Conflict", j);
        }
    } else {
        cJSON_AddStringToObject(j, "error", "unknown");
        ret = send_json(req, "404 Not Found", j);
    }
    free(body);
    return ret;
}

void repl_api_register(httpd_handle_t srv)
{
    const httpd_uri_t uris[] = {
        {.uri = "/repl",   .method = HTTP_GET,    .handler = h_repl},
        {.uri = "/repl",   .method = HTTP_POST,   .handler = h_repl},
        {.uri = "/repl",   .method = HTTP_DELETE, .handler = h_repl},
        {.uri = "/repl/*", .method = HTTP_POST,   .handler = h_repl_do},
    };
    for (size_t i = 0; i < sizeof(uris) / sizeof(uris[0]); i++) {
        httpd_register_uri_handler(srv, &uris[i]);
    }
}
