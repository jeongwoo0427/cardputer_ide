/*
 * HTTP API used by the Mac-side `cide` tool.
 *
 *   GET  /info            platform + runner status (JSON)
 *   GET  /apps            ELF apps on the SD card (JSON)
 *   PUT  /apps/<name>     upload <name>.elf (raw body; ?type=wasm|py for the others);
 *                         &run=1 puts it in CardputerIDE/.run instead (IDE Run: not installed,
 *                         replaces whatever was there)
 *   POST /run/<name>      ?from=run runs the build in CardputerIDE/.run
 *   POST /run/<name>      run it; body = argument string; -> {"run_id":N}
 *   GET  /log?since=N     log bytes after offset N; X-Next / X-State / X-Done-Id headers
 *   POST /reboot          restart the platform (escape hatch for a stuck app)
 *
 * Wi-Fi setup page and endpoints: see pf_web.c. Web IDE files: pf_files.c.
 */
#include <dirent.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_app_desc.h"
#include "esp_heap_caps.h"
#include "esp_vfs_fat.h"
#include "esp_http_server.h"
#include "esp_log.h"
#include "esp_ota_ops.h"
#include "esp_timer.h"
#include "nvs.h"
#include "pf_board.h"
#include "pf_update.h"
#include "esp_system.h"
#include "lwip/sockets.h"
#include "pf_log.h"
#include "pf_net.h"
#include "pf_net_priv.h"
#include "pf_runner.h"

static const char *TAG = "pf_http";

#define UPLOAD_MAX   (512 * 1024)
#define CHUNK        4096
#define LOG_CHUNK    4096   /* small: while an app runs only ~40 KB is free */

/* ---- helpers ---- */

/* Web password (pf_auth.c): session cookie, or the password itself in the
 * X-CIDE-Token header (cide tool). Sends 401 itself. */
static volatile int64_t s_last_req;
static volatile uint32_t s_last_local;      /* our IPv4 address the last request came in on */
int64_t pf_http_last_request_us(void) { return s_last_req; }
uint32_t pf_http_last_local_ip(void) { return s_last_local; }

/* which of our addresses the browser talks to (USB network, Wi-Fi, hotspot) */
static void note_local_ip(httpd_req_t *req)
{
    struct sockaddr_storage ss;
    socklen_t len = sizeof(ss);
    if (getsockname(httpd_req_to_sockfd(req), (struct sockaddr *)&ss, &len) != 0) {
        return;
    }
    if (ss.ss_family == AF_INET) {
        s_last_local = ((struct sockaddr_in *)&ss)->sin_addr.s_addr;
    } else if (ss.ss_family == AF_INET6) {
        const struct sockaddr_in6 *a6 = (const struct sockaddr_in6 *)&ss;
        uint32_t w[4];
        memcpy(w, &a6->sin6_addr, sizeof(w));
        s_last_local = w[3];                /* ::ffff:a.b.c.d (IPv4 on a dual-stack socket) */
    }
}

bool pf_http_authorized(httpd_req_t *req)
{
    s_last_req = esp_timer_get_time();
    note_local_ip(req);
    if (pf_auth_request_ok(req)) {
        /* something done from the IDE (save, build, run, upload, settings) counts like a
         * key press for the idle timers; plain reads (polling, logs) do not */
        if (req->method != HTTP_GET) {
            pf_power_activity();
        }
        return true;
    }
    httpd_resp_set_status(req, "401 Unauthorized");
    httpd_resp_set_type(req, "application/json");
    httpd_resp_sendstr(req, "{\"error\":\"login required\"}\n");
    return false;
}

static esp_err_t send_error(httpd_req_t *req, const char *status, const char *msg)
{
    httpd_resp_set_status(req, status);
    httpd_resp_set_type(req, "text/plain");
    return httpd_resp_sendstr(req, msg);
}

/* "/apps/hello?x=1" -> "hello" */
static bool name_from_uri(const char *uri, const char *prefix, char *out, size_t max)
{
    size_t plen = strlen(prefix);
    if (strncmp(uri, prefix, plen) != 0) {
        return false;
    }
    const char *start = uri + plen;
    size_t n = strcspn(start, "?");
    if (n == 0 || n >= max) {
        return false;
    }
    memcpy(out, start, n);
    out[n] = '\0';
    return pf_app_name_valid(out);
}

static const char *state_str(pf_run_state_t s)
{
    return s == PF_RUN_RUNNING ? "running" : "idle";
}

static void ensure_app_dir(void)
{
    mkdir("/sdcard/CardputerIDE", 0775);
    mkdir(PF_APP_DIR, 0775);
    mkdir(PF_RUN_DIR, 0775);
}

/* the IDE's Run slot keeps one build: empty it before the next */
static void clear_run_dir(const char *keep)
{
    DIR *d = opendir(PF_RUN_DIR);
    if (!d) {
        return;
    }
    struct dirent *e;
    char p[300];
    while ((e = readdir(d)) != NULL) {
        if (e->d_name[0] == '.' || (keep && strcmp(e->d_name, keep) == 0)) {
            continue;
        }
        snprintf(p, sizeof(p), "%s/%s", PF_RUN_DIR, e->d_name);
        unlink(p);
    }
    closedir(d);
}

/* "run=1" / "from=run" in the query */
static bool query_is(httpd_req_t *req, const char *key, const char *want)
{
    char query[48], val[8];
    return httpd_req_get_url_query_str(req, query, sizeof(query)) == ESP_OK &&
           httpd_query_key_value(query, key, val, sizeof(val)) == ESP_OK && strcmp(val, want) == 0;
}

/* ---- handlers ---- */

/* SD card size and free space, re-read at most every 30 s (FAT free count costs a moment) */
static void sd_space(unsigned *total_mb, unsigned *free_mb)
{
    static int64_t at;
    static unsigned t, f;
    int64_t now = esp_timer_get_time();
    if (!at || now - at > 30000000LL) {
        uint64_t tb = 0, fb = 0;
        if (esp_vfs_fat_info("/sdcard", &tb, &fb) == ESP_OK) {
            t = (unsigned)(tb >> 20);
            f = (unsigned)(fb >> 20);
        }
        at = now;
    }
    *total_mb = t;
    *free_mb = f;
}

/* GET /tasks: [{"name","stack_free","prio","core"}], smallest stack_free first */
static esp_err_t h_tasks(httpd_req_t *req)
{
    if (!pf_http_authorized(req)) {
        return ESP_OK;
    }
    pf_task_stat_t *t = malloc(32 * sizeof(pf_task_stat_t));
    if (!t) {
        return httpd_resp_send_500(req);
    }
    int n = pf_board_task_stats(t, 32);
    httpd_resp_set_type(req, "application/json");
    char line[96];
    httpd_resp_sendstr_chunk(req, "[");
    for (int i = 0; i < n; i++) {
        snprintf(line, sizeof(line), "%s{\"name\":\"%s\",\"stack_free\":%u,\"prio\":%u,\"core\":%d}",
                 i ? "," : "", t[i].name, (unsigned)t[i].stack_free, t[i].prio, t[i].core);
        httpd_resp_sendstr_chunk(req, line);
    }
    httpd_resp_sendstr_chunk(req, "]\n");
    free(t);
    return httpd_resp_sendstr_chunk(req, NULL);
}

static esp_err_t h_info(httpd_req_t *req)
{
    if (!pf_http_authorized(req)) {
        return ESP_OK;
    }
    pf_net_status_t net;
    pf_net_get_status(&net);
    pf_runner_status_t run;
    pf_runner_get_status(&run);
    pf_battery_t bat;
    pf_board_battery(&bat);
    const esp_app_desc_t *app = esp_app_get_description();

    char ssid[33];
    strlcpy(ssid, net.state == PF_NET_CONNECTED ? net.ssid : "", sizeof(ssid));
    for (char *c = ssid; *c; c++) {
        if (*c == '"' || *c == '\\' || (unsigned char)*c < 0x20) {
            *c = '?';
        }
    }
    unsigned sd_total, sd_free;
    sd_space(&sd_total, &sd_free);
    const esp_partition_t *run_part = esp_ota_get_running_partition();

    char json[768];
    int len = snprintf(json, sizeof(json),
             "{\"version\":\"%s\",\"host\":\"%s\",\"ip\":\"%s\","
             "\"heap\":%u,\"heap_max\":%u,\"exec\":%u,"
             "\"state\":\"%s\",\"app\":\"%s\",\"run_id\":%lu,\"done_id\":%lu,"
             "\"last_exit\":%d,\"last_err\":%d,\"log_end\":%lu,"
             "\"rssi\":%d,\"bat_pct\":%d,\"bat_mv\":%d,\"usb\":%s,\"charging\":%s}\n",
             app->version, net.host, net.ip,
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT),
             (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT),
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_EXEC),
             state_str(run.state), run.app, (unsigned long)run.run_id,
             (unsigned long)run.done_id, run.has_last ? run.last.exit_code : 0,
             run.has_last ? run.last.err : 0, (unsigned long)pf_log_end(),
             net.state == PF_NET_CONNECTED ? net.rssi : 0, bat.present ? bat.pct : -1, bat.mv,
             bat.usb ? "true" : "false", bat.charging ? "true" : "false");
    if (len > 2 && len < (int)sizeof(json)) {
        len -= 2;   /* reopen the object: drop "}\n" */
        snprintf(json + len, sizeof(json) - len,
                 ",\"heap_total\":%u,\"heap_min\":%u,\"uptime\":%lu,\"net_mode\":\"%s\",\"ssid\":\"%s\","
                 "\"ap_on\":%s,\"ap_clients\":%d,\"sd_total_mb\":%u,\"sd_free_mb\":%u,\"slot\":\"%s\"}\n",
                 (unsigned)heap_caps_get_total_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT),
                 (unsigned)heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT),
                 (unsigned long)(esp_timer_get_time() / 1000000), pf_net_mode_name(net.mode), ssid,
                 net.ap_on ? "true" : "false", net.ap_clients, sd_total, sd_free,
                 run_part ? run_part->label : "?");
    }
    httpd_resp_set_type(req, "application/json");
    return httpd_resp_sendstr(req, json);
}

static esp_err_t h_apps_list(httpd_req_t *req)
{
    if (!pf_http_authorized(req)) {
        return ESP_OK;
    }
    httpd_resp_set_type(req, "application/json");
    httpd_resp_sendstr_chunk(req, "[");
    DIR *dir = opendir(PF_APP_DIR);
    bool first = true;
    if (dir) {
        struct dirent *e;
        while ((e = readdir(dir)) != NULL) {
            size_t n = strlen(e->d_name);
            const char *type;
            size_t ext;
            if (n > 5 && strcasecmp(e->d_name + n - 5, ".wasm") == 0) {
                type = "wasm"; ext = 5;
            } else if (n > 3 && strcasecmp(e->d_name + n - 3, ".py") == 0) {
                type = "py"; ext = 3;
            } else if (n > 4 && strcasecmp(e->d_name + n - 4, ".elf") == 0) {
                type = "elf"; ext = 4;
            } else {
                continue;
            }
            char path[300];
            snprintf(path, sizeof(path), "%s/%s", PF_APP_DIR, e->d_name);
            struct stat st;
            long size = stat(path, &st) == 0 ? (long)st.st_size : -1;
            char item[128];
            snprintf(item, sizeof(item), "%s{\"name\":\"%.*s\",\"type\":\"%s\",\"size\":%ld}",
                     first ? "" : ",", (int)(n - ext), e->d_name, type, size);
            httpd_resp_sendstr_chunk(req, item);
            first = false;
        }
        closedir(dir);
    }
    httpd_resp_sendstr_chunk(req, "]\n");
    return httpd_resp_sendstr_chunk(req, NULL);
}

static esp_err_t h_apps_put(httpd_req_t *req)
{
    if (!pf_http_authorized(req)) {
        return ESP_OK;
    }
    char name[PF_APP_NAME_MAX + 1];
    if (!name_from_uri(req->uri, "/apps/", name, sizeof(name))) {
        return send_error(req, "400 Bad Request", "app name must be [A-Za-z0-9_-]{1,32}\n");
    }
    if (req->content_len == 0 || req->content_len > UPLOAD_MAX) {
        return send_error(req, "413 Payload Too Large", "empty or larger than 512KB\n");
    }
    pf_runner_status_t run;
    pf_runner_get_status(&run);
    if (run.state != PF_RUN_IDLE) {
        return send_error(req, "409 Conflict", "an app is running; try again when it ends\n");
    }

    char query[48], type[8] = "elf";
    if (httpd_req_get_url_query_str(req, query, sizeof(query)) == ESP_OK) {
        httpd_query_key_value(query, "type", type, sizeof(type));
    }
    if (strcmp(type, "elf") != 0 && strcmp(type, "wasm") != 0 && strcmp(type, "py") != 0) {
        return send_error(req, "400 Bad Request", "type must be elf, wasm or py\n");
    }

    ensure_app_dir();
    const bool scratch = query_is(req, "run", "1");
    const char *dir = scratch ? PF_RUN_DIR : PF_APP_DIR;
    char tmp[80], dst[80];
    snprintf(tmp, sizeof(tmp), "%s/%s.tmp", dir, name);
    snprintf(dst, sizeof(dst), "%s/%s.%s", dir, name, type);

    FILE *f = fopen(tmp, "wb");
    char *buf = malloc(CHUNK);
    if (!f || !buf) {
        if (f) {
            fclose(f);
        }
        free(buf);
        return send_error(req, "500 Internal Server Error", "cannot open file on SD\n");
    }

    size_t left = req->content_len;
    bool ok = true;
    while (left > 0) {
        int got = httpd_req_recv(req, buf, left < CHUNK ? left : CHUNK);
        if (got == HTTPD_SOCK_ERR_TIMEOUT) {
            continue;
        }
        if (got <= 0 || fwrite(buf, 1, got, f) != (size_t)got) {
            ok = false;
            break;
        }
        left -= got;
    }
    fclose(f);
    free(buf);

    if (!ok) {
        unlink(tmp);
        return send_error(req, "500 Internal Server Error", "upload interrupted\n");
    }
    if (scratch) {
        char keep[48];
        snprintf(keep, sizeof(keep), "%s.tmp", name);
        clear_run_dir(keep);           /* one build in the Run slot */
    } else {
        /* one app name = one file: drop the other kinds so none shadows this one */
        static const char *const kinds[] = {"elf", "wasm", "py"};
        for (size_t i = 0; i < 3; i++) {
            char other[80];
            snprintf(other, sizeof(other), "%s/%s.%s", PF_APP_DIR, name, kinds[i]);
            unlink(other);             /* FAT rename does not overwrite dst either */
        }
    }
    if (rename(tmp, dst) != 0) {
        return send_error(req, "500 Internal Server Error", "rename failed\n");
    }
    ESP_LOGI(TAG, "uploaded %s (%u bytes)", dst, (unsigned)req->content_len);

    char resp[96];
    snprintf(resp, sizeof(resp), "{\"name\":\"%s\",\"size\":%u,\"run\":%s}\n", name, (unsigned)req->content_len,
             scratch ? "true" : "false");
    httpd_resp_set_type(req, "application/json");
    return httpd_resp_sendstr(req, resp);
}

static esp_err_t h_run(httpd_req_t *req)
{
    if (!pf_http_authorized(req)) {
        return ESP_OK;
    }
    char name[PF_APP_NAME_MAX + 1];
    if (!name_from_uri(req->uri, "/run/", name, sizeof(name))) {
        return send_error(req, "400 Bad Request", "app name must be [A-Za-z0-9_-]{1,32}\n");
    }
    const bool scratch = query_is(req, "from", "run");
    char path[80];
    if (pf_app_find_in(scratch ? PF_RUN_DIR : PF_APP_DIR, name, path, sizeof(path)) == PF_APP_NONE) {
        return send_error(req, "404 Not Found", "no such app on SD; upload it first\n");
    }

    char args[128] = "";
    if (req->content_len >= sizeof(args)) {
        return send_error(req, "413 Payload Too Large", "args longer than 127 bytes\n");
    }
    if (req->content_len > 0) {
        int got = httpd_req_recv(req, args, req->content_len);
        args[got > 0 ? got : 0] = '\0';
    }

    uint32_t run_id = 0;
    esp_err_t err = scratch ? pf_runner_submit_scratch(name, args, &run_id) : pf_runner_submit(name, args, &run_id);
    if (err == ESP_ERR_INVALID_STATE) {
        return send_error(req, "409 Conflict", "another app is running\n");
    } else if (err == ESP_ERR_NO_MEM) {
        return send_error(req, "503 Service Unavailable", "not enough memory to start the app\n");
    } else if (err != ESP_OK) {
        return send_error(req, "400 Bad Request", "cannot start app\n");
    }
    char resp[48];
    snprintf(resp, sizeof(resp), "{\"run_id\":%lu}\n", (unsigned long)run_id);
    httpd_resp_set_type(req, "application/json");
    return httpd_resp_sendstr(req, resp);
}

static esp_err_t h_log(httpd_req_t *req)
{
    if (!pf_http_authorized(req)) {
        return ESP_OK;
    }
    uint32_t since = 0;
    char query[48], val[16];
    if (httpd_req_get_url_query_str(req, query, sizeof(query)) == ESP_OK &&
        httpd_query_key_value(query, "since", val, sizeof(val)) == ESP_OK) {
        since = strtoul(val, NULL, 10);
    }

    char *buf = malloc(LOG_CHUNK);
    if (!buf) {
        return send_error(req, "500 Internal Server Error", "no memory\n");
    }
    uint32_t next = 0;
    size_t n = pf_log_read(since, buf, LOG_CHUNK, &next);

    pf_runner_status_t run;
    pf_runner_get_status(&run);
    char h_next[12], h_done[12], h_run[12], h_exit[12];
    snprintf(h_next, sizeof(h_next), "%lu", (unsigned long)next);
    snprintf(h_done, sizeof(h_done), "%lu", (unsigned long)run.done_id);
    snprintf(h_run, sizeof(h_run), "%lu", (unsigned long)run.run_id);
    snprintf(h_exit, sizeof(h_exit), "%d", run.has_last ? run.last.exit_code : 0);
    httpd_resp_set_hdr(req, "X-Next", h_next);
    httpd_resp_set_hdr(req, "X-State", state_str(run.state));
    httpd_resp_set_hdr(req, "X-Run-Id", h_run);
    httpd_resp_set_hdr(req, "X-Done-Id", h_done);
    httpd_resp_set_hdr(req, "X-Exit", h_exit);
    httpd_resp_set_type(req, "text/plain; charset=utf-8");
    esp_err_t err = httpd_resp_send(req, buf, n);
    free(buf);
    return err;
}

static esp_err_t h_reboot(httpd_req_t *req)
{
    if (!pf_http_authorized(req)) {
        return ESP_OK;
    }
    char q[32], v[12];
    bool serial = httpd_req_get_url_query_str(req, q, sizeof(q)) == ESP_OK &&
                  httpd_query_key_value(q, "usb", v, sizeof(v)) == ESP_OK && strcmp(v, "serial") == 0;
    if (serial) {                       /* one boot with the USB port as serial (esptool) */
        nvs_handle_t h;
        if (nvs_open("cide", NVS_READWRITE, &h) == ESP_OK) {
            nvs_set_i8(h, "usb_once", 1);
            nvs_commit(h);
            nvs_close(h);
        }
    }
    httpd_resp_sendstr(req, serial ? "rebooting (USB serial once)\n" : "rebooting\n");
    ESP_LOGW(TAG, "reboot requested over HTTP%s", serial ? " (USB serial once)" : "");
    vTaskDelay(pdMS_TO_TICKS(300));
    esp_restart();
    return ESP_OK;
}

/*
 * POST /ota[?reboot=0]   body = cardputer_ide.bin
 * Writes the other app slot, checks it, makes it the boot slot and restarts.
 * The new image must run 20 s to be kept (main.c), else the bootloader rolls back.
 */
static esp_err_t h_ota(httpd_req_t *req)
{
    if (!pf_http_authorized(req)) {
        return ESP_OK;
    }
    const esp_partition_t *dst = esp_ota_get_next_update_partition(NULL);
    if (!dst) {
        httpd_resp_set_status(req, "500 Internal Server Error");
        return httpd_resp_sendstr(req, "no OTA slot (old flash layout: flash once over USB)\n");
    }
    if (req->content_len < 64 * 1024 || req->content_len > dst->size) {
        httpd_resp_set_status(req, "413 Payload Too Large");
        return httpd_resp_sendstr(req, "image size out of range\n");
    }
    pf_runner_status_t run;
    pf_runner_get_status(&run);
    if (run.state != PF_RUN_IDLE) {
        httpd_resp_set_status(req, "409 Conflict");
        return httpd_resp_sendstr(req, "an app is running: stop it first\n");
    }
    char *buf = malloc(4096);
    esp_ota_handle_t h = 0;
    esp_err_t err = buf ? esp_ota_begin(dst, OTA_WITH_SEQUENTIAL_WRITES, &h) : ESP_ERR_NO_MEM;
    size_t left = req->content_len;
    int64_t t0 = esp_timer_get_time();
    ESP_LOGI(TAG, "OTA: %u bytes -> %s", (unsigned)left, dst->label);
    while (err == ESP_OK && left > 0) {
        int n = httpd_req_recv(req, buf, left < 4096 ? left : 4096);
        if (n == HTTPD_SOCK_ERR_TIMEOUT) {
            continue;
        }
        if (n <= 0) {
            err = ESP_FAIL;
            break;
        }
        err = esp_ota_write(h, buf, n);
        left -= n;
    }
    free(buf);
    if (h) {
        esp_err_t e2 = esp_ota_end(h);          /* also verifies the image */
        if (err == ESP_OK) {
            err = e2;
        }
    }
    esp_app_desc_t desc = {0};
    if (err == ESP_OK && (esp_ota_get_partition_description(dst, &desc) != ESP_OK ||
                          strcmp(desc.project_name, esp_app_get_description()->project_name) != 0)) {
        err = ESP_ERR_INVALID_VERSION;          /* not a CardputerIDE image */
    }
    if (err == ESP_OK) {
        err = esp_ota_set_boot_partition(dst);
    }
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "OTA failed: %s", esp_err_to_name(err));
        httpd_resp_set_status(req, "400 Bad Request");
        char msg[96];
        snprintf(msg, sizeof(msg), "update failed: %s%s\n", esp_err_to_name(err),
                 err == ESP_ERR_INVALID_VERSION ? " (not a cardputer_ide image)" : "");
        return httpd_resp_sendstr(req, msg);
    }
    char q[32], v[8];
    bool reboot = !(httpd_req_get_url_query_str(req, q, sizeof(q)) == ESP_OK &&
                    httpd_query_key_value(q, "reboot", v, sizeof(v)) == ESP_OK && v[0] == '0');
    char json[160];
    snprintf(json, sizeof(json), "{\"ok\":true,\"version\":\"%s\",\"slot\":\"%s\",\"ms\":%lld,\"reboot\":%s}\n",
             desc.version, dst->label, (long long)((esp_timer_get_time() - t0) / 1000), reboot ? "true" : "false");
    ESP_LOGW(TAG, "OTA ok: %s -> %s%s", desc.version, dst->label, reboot ? ", restarting" : "");
    httpd_resp_set_type(req, "application/json");
    httpd_resp_sendstr(req, json);
    if (reboot) {
        vTaskDelay(pdMS_TO_TICKS(500));
        esp_restart();
    }
    return ESP_OK;
}

/*
 * GET  /update[?check=1]          status (and start a check)
 * POST /update?what=www|fw|all    download the web IDE and/or the firmware
 */
static esp_err_t h_update(httpd_req_t *req)
{
    if (!pf_http_authorized(req)) {
        return ESP_OK;
    }
    char q[48], v[8];
    bool has_q = httpd_req_get_url_query_str(req, q, sizeof(q)) == ESP_OK;
    esp_err_t err = ESP_OK;
    if (req->method == HTTP_POST) {
        int what = 0;
        if (has_q && httpd_query_key_value(q, "what", v, sizeof(v)) == ESP_OK) {
            what = !strcmp(v, "www") ? PF_UPD_WWW : !strcmp(v, "fw") ? PF_UPD_FW : !strcmp(v, "all") ? (PF_UPD_WWW | PF_UPD_FW) : 0;
        }
        err = what ? pf_update_request(what) : ESP_ERR_INVALID_ARG;
    } else if (has_q && httpd_query_key_value(q, "check", v, sizeof(v)) == ESP_OK && v[0] == '1') {
        err = pf_update_request(PF_UPD_CHECK);
    }
    pf_update_status_t u;
    pf_update_get_status(&u);
    static const char *const st[] = {"idle", "checking", "downloading", "done", "error"};
    char json[400];
    snprintf(json, sizeof(json),
             "{\"state\":\"%s\",\"current\":\"%s\",\"latest\":\"%s\",\"www\":\"%s\",\"checked\":%s,"
             "\"fw_newer\":%s,\"www_stale\":%s,\"what\":\"%s\",\"done\":%lu,\"total\":%lu,\"msg\":\"%s\",\"accepted\":%s}\n",
             st[u.state], u.current, u.latest, u.www, u.checked ? "true" : "false", u.fw_newer ? "true" : "false",
             u.www_stale ? "true" : "false", u.what, (unsigned long)u.done, (unsigned long)u.total, u.msg,
             err == ESP_OK ? "true" : "false");
    httpd_resp_set_type(req, "application/json");
    return httpd_resp_sendstr(req, json);
}

static void (*s_extra_reg)(httpd_handle_t);
void pf_http_set_extra(void (*reg)(httpd_handle_t)) { s_extra_reg = reg; }

static httpd_handle_t s_srv;

void pf_http_stop(void)
{
    if (s_srv) {
        httpd_stop(s_srv);
        s_srv = NULL;
        ESP_LOGI(TAG, "HTTP API stopped");
    }
}

esp_err_t pf_http_start(void)
{
    if (s_srv) {
        return ESP_OK;
    }
    httpd_config_t cfg = HTTPD_DEFAULT_CONFIG();
    cfg.uri_match_fn = httpd_uri_match_wildcard;
    cfg.stack_size = 6144;
    cfg.max_uri_handlers = 48;
    cfg.recv_wait_timeout = 10;
    cfg.lru_purge_enable = true;

    httpd_handle_t srv;
    esp_err_t err = httpd_start(&srv, &cfg);
    if (err != ESP_OK) {
        return err;
    }
    const httpd_uri_t uris[] = {
        {.uri = "/info",   .method = HTTP_GET,  .handler = h_info},
        {.uri = "/tasks",  .method = HTTP_GET,  .handler = h_tasks},
        {.uri = "/apps",   .method = HTTP_GET,  .handler = h_apps_list},
        {.uri = "/apps/*", .method = HTTP_PUT,  .handler = h_apps_put},
        {.uri = "/run/*",  .method = HTTP_POST, .handler = h_run},
        {.uri = "/log",    .method = HTTP_GET,  .handler = h_log},
        {.uri = "/reboot", .method = HTTP_POST, .handler = h_reboot},
        {.uri = "/ota",    .method = HTTP_POST, .handler = h_ota},
        {.uri = "/update", .method = HTTP_GET,  .handler = h_update},
        {.uri = "/update", .method = HTTP_POST, .handler = h_update},
    };
    for (size_t i = 0; i < sizeof(uris) / sizeof(uris[0]); i++) {
        httpd_register_uri_handler(srv, &uris[i]);
    }
    pf_auth_register(srv);
    pf_web_register(srv);
    if (s_extra_reg) {
        s_extra_reg(srv);         /* handlers that live outside pf_net (main: /device) */
    }
    pf_files_register(srv);   /* has the catch-all GET: keep last */
    s_srv = srv;
    ESP_LOGI(TAG, "HTTP API on port %d", cfg.server_port);
    return ESP_OK;
}
