/*
 * Web password (P7+). Optional: until one is set on the device (WebIDE menu),
 * the web API is open, as before.
 *
 * NVS "cide"/webpass = "<salt hex>:<sha256(salt + password) hex>"
 * Browser: POST /auth/login (body = password) -> cookie cide_s (session, kept
 * in RTC memory: it survives a reboot or update, not a power-off). CLI tools send the password itself in the
 * X-CIDE-Token header.
 *
 *   GET  /auth          {"required":bool,"ok":bool}
 *   POST /auth/login    body: password
 *   POST /auth/logout
 */
#include <stdio.h>
#include <stddef.h>
#include <string.h>
#include "esp_attr.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_http_server.h"
#include "esp_log.h"
#include "esp_random.h"
#include "mbedtls/sha256.h"
#include "nvs.h"
#include "pf_net.h"
#include "pf_net_priv.h"

static const char *TAG = "pf_auth";

#define SESSIONS 6
#define SESS_MAGIC 0x43494453u   /* "CIDS" */
static char s_rec[16 * 2 + 1 + 64 + 1];         /* salt:hash, "" = no password */
typedef struct {
    uint32_t magic;
    int next;
    char s[SESSIONS][33];
    uint32_t sum;
} sess_store_t;
static RTC_NOINIT_ATTR sess_store_t s_store;     /* survives software resets (OTA, reboot) */
#define s_sessions  s_store.s
#define s_next_slot s_store.next

static uint32_t sess_sum(void)
{
    uint32_t h = 2166136261u;
    const uint8_t *p = (const uint8_t *)&s_store;
    for (size_t i = 0; i < offsetof(sess_store_t, sum); i++) {
        h = (h ^ p[i]) * 16777619u;
    }
    return h;
}
#define SESS_SEAL() (s_store.sum = sess_sum())
static portMUX_TYPE s_mux = portMUX_INITIALIZER_UNLOCKED;

static void hex(const uint8_t *b, size_t n, char *out)
{
    for (size_t i = 0; i < n; i++) {
        sprintf(out + i * 2, "%02x", b[i]);
    }
}

static void hash(const char *salt_hex, const char *pw, char out[65])
{
    mbedtls_sha256_context c;
    uint8_t d[32];
    mbedtls_sha256_init(&c);
    mbedtls_sha256_starts(&c, 0);
    mbedtls_sha256_update(&c, (const uint8_t *)salt_hex, strlen(salt_hex));
    mbedtls_sha256_update(&c, (const uint8_t *)pw, strlen(pw));
    mbedtls_sha256_finish(&c, d);
    mbedtls_sha256_free(&c);
    hex(d, 32, out);
}

bool pf_auth_required(void)
{
    return s_rec[0] != '\0';
}

static bool check_password(const char *pw)
{
    if (!pf_auth_required()) {
        return true;
    }
    char salt[33], want[65], got[65];
    const char *colon = strchr(s_rec, ':');
    if (!colon || colon - s_rec != 32) {
        return false;
    }
    memcpy(salt, s_rec, 32);
    salt[32] = '\0';
    strlcpy(want, colon + 1, sizeof(want));
    hash(salt, pw, got);
    /* constant-time compare */
    uint8_t diff = 0;
    for (int i = 0; i < 64; i++) {
        diff |= (uint8_t)(got[i] ^ want[i]);
    }
    return diff == 0;
}

esp_err_t pf_auth_set_password(const char *pw)
{
    char rec[sizeof(s_rec)] = "";
    if (pw && pw[0]) {
        uint8_t salt[16];
        esp_fill_random(salt, sizeof(salt));
        char salt_hex[33], h[65];
        hex(salt, sizeof(salt), salt_hex);
        hash(salt_hex, pw, h);
        snprintf(rec, sizeof(rec), "%s:%s", salt_hex, h);
    }
    nvs_handle_t nh;
    esp_err_t err = nvs_open("cide", NVS_READWRITE, &nh);
    if (err == ESP_OK) {
        err = rec[0] ? nvs_set_str(nh, "webpass", rec) : nvs_erase_key(nh, "webpass");
        if (err == ESP_ERR_NVS_NOT_FOUND) {
            err = ESP_OK;
        }
        if (err == ESP_OK) {
            err = nvs_commit(nh);
        }
        nvs_close(nh);
    }
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "cannot save the web password: %s", esp_err_to_name(err));
        return err;
    }
    portENTER_CRITICAL(&s_mux);
    strlcpy(s_rec, rec, sizeof(s_rec));
    memset(s_sessions, 0, sizeof(s_sessions));   /* sign everyone out */
    SESS_SEAL();
    portEXIT_CRITICAL(&s_mux);
    ESP_LOGI(TAG, "web password %s", rec[0] ? "set" : "removed");
    return ESP_OK;
}

void pf_auth_init(const char *legacy_token)
{
    if (s_store.magic != SESS_MAGIC || s_store.sum != sess_sum() || s_store.next < 0 || s_store.next >= SESSIONS) {
        memset(&s_store, 0, sizeof(s_store));        /* power-on: RTC memory holds garbage */
        s_store.magic = SESS_MAGIC;
        SESS_SEAL();
    }
    for (int i = 0; i < SESSIONS; i++) {
        s_store.s[i][32] = '\0';
    }
    nvs_handle_t nh;
    if (nvs_open("cide", NVS_READONLY, &nh) == ESP_OK) {
        size_t len = sizeof(s_rec);
        if (nvs_get_str(nh, "webpass", s_rec, &len) != ESP_OK) {
            s_rec[0] = '\0';
        }
        nvs_close(nh);
    }
    /* P2-P5 had a plain API token: it becomes the password */
    if (!s_rec[0] && legacy_token && legacy_token[0]) {
        pf_auth_set_password(legacy_token);
    }
    ESP_LOGI(TAG, "web password %s", s_rec[0] ? "required" : "not set");
}

static bool session_ok(const char *tok)
{
    if (strlen(tok) != 32) {
        return false;
    }
    bool ok = false;
    portENTER_CRITICAL(&s_mux);
    for (int i = 0; i < SESSIONS; i++) {
        if (s_sessions[i][0] && strcmp(s_sessions[i], tok) == 0) {
            ok = true;
        }
    }
    portEXIT_CRITICAL(&s_mux);
    return ok;
}

bool pf_auth_request_ok(httpd_req_t *req)
{
    if (!pf_auth_required()) {
        return true;
    }
    char v[48];
    size_t len = sizeof(v);
    if (httpd_req_get_cookie_val(req, "cide_s", v, &len) == ESP_OK && session_ok(v)) {
        return true;
    }
    char pw[65];
    if (httpd_req_get_hdr_value_str(req, "X-CIDE-Token", pw, sizeof(pw)) == ESP_OK && check_password(pw)) {
        return true;
    }
    return false;
}

/* ---- handlers ---- */

static esp_err_t h_auth(httpd_req_t *req)
{
    char out[48];
    snprintf(out, sizeof(out), "{\"required\":%s,\"ok\":%s}\n", pf_auth_required() ? "true" : "false",
             pf_auth_request_ok(req) ? "true" : "false");
    httpd_resp_set_type(req, "application/json");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    return httpd_resp_sendstr(req, out);
}

static esp_err_t h_login(httpd_req_t *req)
{
    char pw[65];
    int n = req->content_len < sizeof(pw) ? (int)req->content_len : -1;
    if (n < 0 || (n > 0 && httpd_req_recv(req, pw, n) != n)) {
        httpd_resp_set_status(req, "400 Bad Request");
        return httpd_resp_sendstr(req, "{\"ok\":false}\n");
    }
    pw[n] = '\0';
    httpd_resp_set_type(req, "application/json");
    if (!check_password(pw)) {
        memset(pw, 0, sizeof(pw));
        vTaskDelay(pdMS_TO_TICKS(800));   /* slow down guessing */
        ESP_LOGW(TAG, "wrong web password");
        httpd_resp_set_status(req, "401 Unauthorized");
        return httpd_resp_sendstr(req, "{\"ok\":false}\n");
    }
    memset(pw, 0, sizeof(pw));
    uint8_t r[16];
    esp_fill_random(r, sizeof(r));
    char tok[33];
    hex(r, sizeof(r), tok);
    portENTER_CRITICAL(&s_mux);
    strlcpy(s_sessions[s_next_slot], tok, sizeof(s_sessions[0]));
    s_next_slot = (s_next_slot + 1) % SESSIONS;
    SESS_SEAL();
    portEXIT_CRITICAL(&s_mux);
    static char cookie[96];   /* must live until the response is sent */
    snprintf(cookie, sizeof(cookie), "cide_s=%s; Path=/; HttpOnly; SameSite=Strict", tok);
    httpd_resp_set_hdr(req, "Set-Cookie", cookie);
    return httpd_resp_sendstr(req, "{\"ok\":true}\n");
}

static esp_err_t h_logout(httpd_req_t *req)
{
    char v[48];
    size_t len = sizeof(v);
    if (httpd_req_get_cookie_val(req, "cide_s", v, &len) == ESP_OK) {
        portENTER_CRITICAL(&s_mux);
        for (int i = 0; i < SESSIONS; i++) {
            if (strcmp(s_sessions[i], v) == 0) {
                s_sessions[i][0] = '\0';
            }
        }
        SESS_SEAL();
        portEXIT_CRITICAL(&s_mux);
    }
    httpd_resp_set_hdr(req, "Set-Cookie", "cide_s=; Path=/; Max-Age=0");
    httpd_resp_set_type(req, "application/json");
    return httpd_resp_sendstr(req, "{\"ok\":true}\n");
}

void pf_auth_register(httpd_handle_t srv)
{
    const httpd_uri_t uris[] = {
        {.uri = "/auth",        .method = HTTP_GET,  .handler = h_auth},
        {.uri = "/auth/login",  .method = HTTP_POST, .handler = h_login},
        {.uri = "/auth/logout", .method = HTTP_POST, .handler = h_logout},
    };
    for (size_t i = 0; i < sizeof(uris) / sizeof(uris[0]); i++) {
        httpd_register_uri_handler(srv, &uris[i]);
    }
}
