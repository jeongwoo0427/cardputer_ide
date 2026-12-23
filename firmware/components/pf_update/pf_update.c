/*
 * Internet updates: web IDE files to the SD card, firmware over the air.
 * One worker task does all network work (TLS needs a big stack); the UI and
 * the HTTP API only queue jobs and read the status.
 */
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include "freertos/FreeRTOS.h"
#include "freertos/event_groups.h"
#include "freertos/task.h"
#include "cJSON.h"
#include "esp_app_desc.h"
#include "esp_crt_bundle.h"
#include "esp_event.h"
#include "esp_http_client.h"
#include "esp_https_ota.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_system.h"
#include "mbedtls/sha256.h"
#include "pf_update.h"

static const char *TAG = "pf_update";

#define MANIFEST_MAX (8 * 1024)
#define WWW_MAX      16

static portMUX_TYPE s_mux = portMUX_INITIALIZER_UNLOCKED;
#define LOCK()   portENTER_CRITICAL(&s_mux)     /* never block in here */
#define UNLOCK() portEXIT_CRITICAL(&s_mux)

static pf_update_status_t s_st;
static EventGroupHandle_t s_jobs;
static bool s_auto_done;

typedef struct {
    char file[32];
    uint32_t size;
    char sha[65];
} www_file_t;

static www_file_t s_www[WWW_MAX];
static int s_nwww;
static uint32_t s_fw_size;

/* ---------- helpers ---------- */

int pf_update_vercmp(const char *a, const char *b)
{
    for (int i = 0; i < 4; i++) {
        long x = 0, y = 0;
        if (a && *a && *a != '-') {
            x = strtol(a, (char **)&a, 10);
        }
        if (b && *b && *b != '-') {
            y = strtol(b, (char **)&b, 10);
        }
        if (x != y) {
            return x < y ? -1 : 1;
        }
        if (a && *a == '.') {
            a++;
        }
        if (b && *b == '.') {
            b++;
        }
    }
    return 0;
}

static void set_state(pf_upd_state_t st, const char *msg)
{
    LOCK();
    s_st.state = st;
    if (msg) {
        strlcpy(s_st.msg, msg, sizeof(s_st.msg));
    }
    UNLOCK();
}

static void set_progress(const char *what, uint32_t done, uint32_t total)
{
    LOCK();
    if (what) {
        strlcpy(s_st.what, what, sizeof(s_st.what));
    }
    s_st.done = done;
    s_st.total = total;
    UNLOCK();
}

static void read_www_version(char *out, size_t n)
{
    out[0] = '\0';
    FILE *f = fopen(PF_WWW_DIR "/VERSION", "r");
    if (f) {
        if (fgets(out, n, f)) {
            out[strcspn(out, "\r\n ")] = '\0';
        }
        fclose(f);
    }
}

static bool ide_present(void)
{
    struct stat st;
    return stat(PF_WWW_DIR "/index.html.gz", &st) == 0 && stat(PF_WWW_DIR "/app.js.gz", &st) == 0;
}

static esp_http_client_handle_t open_url(const char *url, int64_t *len)
{
    esp_http_client_config_t cfg = {
        .url = url,
        .crt_bundle_attach = esp_crt_bundle_attach,
        .timeout_ms = 20000,
        .buffer_size = 2048,
        .max_redirection_count = 5,
        .keep_alive_enable = false,
    };
    esp_http_client_handle_t c = esp_http_client_init(&cfg);
    if (!c) {
        return NULL;
    }
    for (int hop = 0; hop < 5; hop++) {
        if (esp_http_client_open(c, 0) != ESP_OK) {
            break;
        }
        *len = esp_http_client_fetch_headers(c);
        int code = esp_http_client_get_status_code(c);
        if (code == 200) {
            return c;
        }
        if (code == 301 || code == 302 || code == 307 || code == 308) {
            esp_http_client_set_redirection(c);
            esp_http_client_close(c);
            continue;
        }
        ESP_LOGW(TAG, "%s: HTTP %d", url, code);
        break;
    }
    esp_http_client_cleanup(c);
    return NULL;
}

static char *get_text(const char *url, size_t max)
{
    int64_t len = 0;
    esp_http_client_handle_t c = open_url(url, &len);
    if (!c) {
        return NULL;
    }
    char *buf = malloc(max + 1);
    size_t got = 0;
    while (buf && got < max) {
        int n = esp_http_client_read(c, buf + got, max - got);
        if (n <= 0) {
            break;
        }
        got += n;
    }
    if (buf) {
        buf[got] = '\0';
    }
    esp_http_client_close(c);
    esp_http_client_cleanup(c);
    return buf;
}

/* Download url -> path (via a temp file), checking size and sha256 when given. */
static esp_err_t get_file(const char *url, const char *path, const char *label, uint32_t size, const char *sha_hex)
{
    int64_t len = 0;
    esp_http_client_handle_t c = open_url(url, &len);
    if (!c) {
        return ESP_ERR_NOT_FOUND;
    }
    char tmp[96];
    snprintf(tmp, sizeof(tmp), "%s.part", path);
    FILE *f = fopen(tmp, "wb");
    char *buf = malloc(4096);
    esp_err_t err = (f && buf) ? ESP_OK : ESP_ERR_NO_MEM;
    mbedtls_sha256_context sha;
    mbedtls_sha256_init(&sha);
    mbedtls_sha256_starts(&sha, 0);
    uint32_t got = 0, total = size ? size : (len > 0 ? (uint32_t)len : 0);
    set_progress(label, 0, total);
    while (err == ESP_OK) {
        int n = esp_http_client_read(c, buf, 4096);
        if (n < 0) {
            err = ESP_FAIL;
        }
        if (n <= 0) {
            break;
        }
        if (fwrite(buf, 1, n, f) != (size_t)n) {
            err = ESP_FAIL;
            break;
        }
        mbedtls_sha256_update(&sha, (const unsigned char *)buf, n);
        got += n;
        set_progress(NULL, got, total);
    }
    uint8_t dig[32];
    mbedtls_sha256_finish(&sha, dig);
    mbedtls_sha256_free(&sha);
    free(buf);
    if (f) {
        fclose(f);
    }
    esp_http_client_close(c);
    esp_http_client_cleanup(c);
    if (err == ESP_OK && size && got != size) {
        err = ESP_ERR_INVALID_SIZE;
    }
    if (err == ESP_OK && sha_hex && sha_hex[0]) {
        char hex[65];
        for (int i = 0; i < 32; i++) {
            snprintf(hex + i * 2, 3, "%02x", dig[i]);
        }
        if (strcasecmp(hex, sha_hex) != 0) {
            err = ESP_ERR_INVALID_CRC;
        }
    }
    if (err == ESP_OK) {
        unlink(path);
        if (rename(tmp, path) != 0) {
            err = ESP_FAIL;
        }
    }
    if (err != ESP_OK) {
        unlink(tmp);
        ESP_LOGE(TAG, "%s: %s", label, esp_err_to_name(err));
    }
    return err;
}

/* ---------- jobs ---------- */

static esp_err_t do_check(void)
{
    set_state(PF_UPD_CHECKING, "checking...");
    char *txt = get_text(PF_UPDATE_BASE_URL "/manifest.json", MANIFEST_MAX);
    if (!txt) {
        set_state(PF_UPD_ERROR, "cannot reach the update server");
        return ESP_FAIL;
    }
    cJSON *j = cJSON_Parse(txt);
    free(txt);
    const cJSON *ver = cJSON_GetObjectItem(j, "version");
    if (!cJSON_IsString(ver)) {
        cJSON_Delete(j);
        set_state(PF_UPD_ERROR, "bad manifest");
        return ESP_FAIL;
    }
    s_nwww = 0;
    const cJSON *w;
    cJSON_ArrayForEach(w, cJSON_GetObjectItem(j, "www")) {
        const cJSON *fn = cJSON_GetObjectItem(w, "file");
        if (!cJSON_IsString(fn) || s_nwww >= WWW_MAX || strchr(fn->valuestring, '/') ||
            strlen(fn->valuestring) >= sizeof(s_www[0].file)) {
            continue;
        }
        www_file_t *e = &s_www[s_nwww++];
        strlcpy(e->file, fn->valuestring, sizeof(e->file));
        const cJSON *sz = cJSON_GetObjectItem(w, "size"), *sh = cJSON_GetObjectItem(w, "sha256");
        e->size = cJSON_IsNumber(sz) ? (uint32_t)sz->valuedouble : 0;
        strlcpy(e->sha, cJSON_IsString(sh) ? sh->valuestring : "", sizeof(e->sha));
    }
    const cJSON *fw = cJSON_GetObjectItem(j, "firmware");
    const cJSON *fsz = cJSON_GetObjectItem(fw, "size");
    s_fw_size = cJSON_IsNumber(fsz) ? (uint32_t)fsz->valuedouble : 0;

    char www[24];
    read_www_version(www, sizeof(www));
    bool have_ide = ide_present();      /* SD access: never inside LOCK (interrupts are off there) */
    LOCK();
    strlcpy(s_st.latest, ver->valuestring, sizeof(s_st.latest));
    strlcpy(s_st.www, www, sizeof(s_st.www));
    s_st.checked = true;
    s_st.fw_newer = pf_update_vercmp(s_st.latest, s_st.current) > 0;
    s_st.www_stale = !have_ide || strcmp(www, s_st.latest) != 0;
    UNLOCK();
    cJSON_Delete(j);
    ESP_LOGI(TAG, "latest %s (running %s, IDE %s)", s_st.latest, s_st.current, www[0] ? www : "none");
    set_state(PF_UPD_DONE, s_st.fw_newer ? "update available" : "up to date");
    return ESP_OK;
}

static esp_err_t do_www(void)
{
    set_state(PF_UPD_DOWNLOADING, "downloading web IDE...");
    mkdir(PF_WWW_DIR, 0775);
    for (int i = 0; i < s_nwww; i++) {
        char url[160], path[96];
        snprintf(url, sizeof(url), PF_UPDATE_BASE_URL "/www/%s", s_www[i].file);
        snprintf(path, sizeof(path), PF_WWW_DIR "/%s", s_www[i].file);
        if (get_file(url, path, s_www[i].file, s_www[i].size, s_www[i].sha) != ESP_OK) {
            char m[64];
            snprintf(m, sizeof(m), "IDE download failed: %.30s", s_www[i].file);
            set_state(PF_UPD_ERROR, m);
            return ESP_FAIL;
        }
    }
    FILE *f = fopen(PF_WWW_DIR "/VERSION", "w");
    if (f) {
        fprintf(f, "%s\n", s_st.latest);
        fclose(f);
    }
    LOCK();
    strlcpy(s_st.www, s_st.latest, sizeof(s_st.www));
    s_st.www_stale = false;
    UNLOCK();
    ESP_LOGI(TAG, "web IDE %s installed on the SD card", s_st.latest);
    set_state(PF_UPD_DONE, "web IDE updated");
    return ESP_OK;
}

static esp_err_t do_fw(void)
{
    set_state(PF_UPD_DOWNLOADING, "downloading firmware...");
    esp_http_client_config_t http = {
        .url = PF_UPDATE_BASE_URL "/cardputer_ide.bin",
        .crt_bundle_attach = esp_crt_bundle_attach,
        .timeout_ms = 20000,
        .buffer_size = 2048,
        .max_redirection_count = 5,
        .keep_alive_enable = false,
    };
    esp_https_ota_config_t cfg = {.http_config = &http};
    esp_https_ota_handle_t h = NULL;
    esp_err_t err = esp_https_ota_begin(&cfg, &h);
    if (err == ESP_OK) {
        esp_app_desc_t desc;
        if (esp_https_ota_get_img_desc(h, &desc) == ESP_OK &&
            strcmp(desc.project_name, esp_app_get_description()->project_name) != 0) {
            err = ESP_ERR_INVALID_VERSION;
        }
    }
    int total = s_fw_size;
    set_progress("cardputer_ide.bin", 0, total);
    while (err == ESP_OK) {
        err = esp_https_ota_perform(h);
        if (err != ESP_ERR_HTTPS_OTA_IN_PROGRESS) {
            break;
        }
        err = ESP_OK;
        set_progress(NULL, esp_https_ota_get_image_len_read(h), total ? total : esp_https_ota_get_image_size(h));
    }
    if (err == ESP_OK && !esp_https_ota_is_complete_data_received(h)) {
        err = ESP_ERR_INVALID_SIZE;
    }
    if (h) {
        esp_err_t e2 = err == ESP_OK ? esp_https_ota_finish(h) : (esp_https_ota_abort(h), err);
        err = e2;
    }
    if (err != ESP_OK) {
        char m[64];
        snprintf(m, sizeof(m), "firmware update failed: %s", esp_err_to_name(err));
        set_state(PF_UPD_ERROR, m);
        return err;
    }
    LOCK();
    s_st.reboot_pending = true;
    UNLOCK();
    set_state(PF_UPD_DONE, "firmware updated, restarting");
    ESP_LOGW(TAG, "firmware %s written, restarting", s_st.latest);
    vTaskDelay(pdMS_TO_TICKS(2500));
    esp_restart();
    return ESP_OK;
}

#define JOB_BITS (PF_UPD_CHECK | PF_UPD_WWW | PF_UPD_FW | 8)
static volatile bool s_worker;

/* The worker (8 KB stack) only exists while there is a job: RAM is tight. */
static void worker(void *arg)
{
    while (1) {
        EventBits_t b = xEventGroupWaitBits(s_jobs, JOB_BITS, pdTRUE, pdFALSE, pdMS_TO_TICKS(2000));
        if (!(b & JOB_BITS)) {
            s_worker = false;
            if (xEventGroupGetBits(s_jobs) & JOB_BITS) {   /* a job slipped in meanwhile */
                s_worker = true;
                continue;
            }
            vTaskDelete(NULL);
        }
        bool auto_job = b & 8;
        if (do_check() != ESP_OK) {
            continue;
        }
        if (auto_job) {
            /* only fill a missing IDE by itself; replacing one is the user's call */
            if (!ide_present()) {
                ESP_LOGI(TAG, "no web IDE on the SD card: downloading %s", s_st.latest);
                do_www();
            }
            continue;
        }
        if ((b & PF_UPD_WWW) && do_www() != ESP_OK) {
            continue;
        }
        if (b & PF_UPD_FW) {
            do_fw();
        }
    }
}

static void kick_worker(void)
{
    if (!s_worker) {
        s_worker = true;
        if (xTaskCreate(worker, "pf_update", 8192, NULL, 3, NULL) != pdPASS) {
            s_worker = false;
            ESP_LOGE(TAG, "no memory for the update task");
        }
    }
}

static void on_ip(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    /* Only when the web IDE is missing: a TLS check at every boot splits the heap
     * (largest free block 74 -> 31 KB). Updates are checked from the menu or the IDE. */
    if (!s_auto_done && !ide_present()) {          /* once per boot, after the first address */
        s_auto_done = true;
        xEventGroupSetBits(s_jobs, 8);
        kick_worker();
    }
}

/* ---------- API ---------- */

esp_err_t pf_update_start(void)
{
    static const char *const dirs[] = {"/sdcard/CardputerIDE", "/sdcard/CardputerIDE/src", "/sdcard/CardputerIDE/apps",
                                       "/sdcard/CardputerIDE/ide", "/sdcard/CardputerIDE/music", PF_WWW_DIR};
    for (size_t i = 0; i < sizeof(dirs) / sizeof(dirs[0]); i++) {
        mkdir(dirs[i], 0775);
    }
    strlcpy(s_st.current, esp_app_get_description()->version, sizeof(s_st.current));
    read_www_version(s_st.www, sizeof(s_st.www));
    s_jobs = xEventGroupCreate();
    if (!s_jobs) {
        return ESP_ERR_NO_MEM;
    }
    esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP, on_ip, NULL);
    return ESP_OK;
}

esp_err_t pf_update_request(int what)
{
    if (!s_jobs) {
        return ESP_ERR_INVALID_STATE;
    }
    LOCK();
    bool busy = s_st.state == PF_UPD_CHECKING || s_st.state == PF_UPD_DOWNLOADING;
    UNLOCK();
    if (busy) {
        return ESP_ERR_INVALID_STATE;
    }
    xEventGroupSetBits(s_jobs, what & (PF_UPD_CHECK | PF_UPD_WWW | PF_UPD_FW));
    kick_worker();
    return ESP_OK;
}

void pf_update_get_status(pf_update_status_t *out)
{
    LOCK();
    *out = s_st;
    UNLOCK();
}
