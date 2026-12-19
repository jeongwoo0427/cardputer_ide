/*
 * Files for the web IDE (P6). Everything lives on the SD card under cpx/.
 *
 *   GET  /src              app source folders: [{"name":..,"files":[..]}]
 *   GET  /src/<app>/<f>    a source file (text)
 *   PUT  /src/<app>/<f>    save a source file
 *   PUT  /www/<path>       install a web IDE file (cpx/www/<path>)
 *   POST /stop             stop the running app
 *   GET  /<path>           static file from cpx/www (index.html for "/"),
 *                          <path>.gz is sent gzip-encoded when it exists
 *
 * Names: each path segment is [A-Za-z0-9._-], not starting with '.'.
 */
#include <dirent.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>
#include "esp_http_server.h"
#include "esp_log.h"
#include "pf_net.h"
#include "pf_net_priv.h"
#include "pf_runner.h"

static const char *TAG = "pf_files";

#define SRC_DIR   "/sdcard/cpx/src"
#define WWW_DIR   "/sdcard/cpx/www"
#define CHUNK     4096
#define SRC_MAX   (64 * 1024)
#define WWW_MAX   (2 * 1024 * 1024)
#define PATH_MAX_ 160

static esp_err_t send_err(httpd_req_t *req, const char *status, const char *msg)
{
    httpd_resp_set_status(req, status);
    httpd_resp_set_type(req, "text/plain");
    return httpd_resp_sendstr(req, msg);
}

/* "a/b.c" style relative path; depth <= max_depth segments. */
static bool rel_path_ok(const char *p, int max_depth)
{
    if (!*p || strlen(p) > 96) {
        return false;
    }
    int depth = 0;
    const char *seg = p;
    for (const char *c = p;; c++) {
        if (*c == '/' || *c == '\0') {
            size_t n = c - seg;
            if (n == 0 || seg[0] == '.' || ++depth > max_depth) {
                return false;
            }
            if (*c == '\0') {
                return true;
            }
            seg = c + 1;
        } else if (!((*c >= 'a' && *c <= 'z') || (*c >= 'A' && *c <= 'Z') || (*c >= '0' && *c <= '9') ||
                     *c == '.' || *c == '_' || *c == '-')) {
            return false;
        }
    }
}

/* uri after prefix, without the query string */
static bool uri_rest(const char *uri, const char *prefix, char *out, size_t max)
{
    size_t pl = strlen(prefix);
    if (strncmp(uri, prefix, pl) != 0) {
        return false;
    }
    size_t n = strcspn(uri + pl, "?#");
    if (n >= max) {
        return false;
    }
    memcpy(out, uri + pl, n);
    out[n] = '\0';
    return true;
}

static void mkdirs_for(const char *file)
{
    char tmp[PATH_MAX_];
    strlcpy(tmp, file, sizeof(tmp));
    for (char *c = tmp + 1; *c; c++) {
        if (*c == '/') {
            *c = '\0';
            mkdir(tmp, 0775);
            *c = '/';
        }
    }
}

/* Receive the body into dst (via a temp file, then rename). */
static esp_err_t receive_file(httpd_req_t *req, const char *dst, size_t max)
{
    if (req->content_len > max) {
        return send_err(req, "413 Payload Too Large", "file too large\n");
    }
    mkdirs_for(dst);
    char tmp[PATH_MAX_ + 4];
    snprintf(tmp, sizeof(tmp), "%s.tm", dst);
    FILE *f = fopen(tmp, "wb");
    char *buf = malloc(CHUNK);
    if (!f || !buf) {
        if (f) {
            fclose(f);
        }
        free(buf);
        return send_err(req, "500 Internal Server Error", "cannot write to SD\n");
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
        return send_err(req, "500 Internal Server Error", "upload interrupted\n");
    }
    unlink(dst);                 /* FAT rename does not overwrite */
    if (rename(tmp, dst) != 0) {
        return send_err(req, "500 Internal Server Error", "rename failed\n");
    }
    ESP_LOGI(TAG, "saved %s (%u bytes)", dst, (unsigned)req->content_len);
    char resp[48];
    snprintf(resp, sizeof(resp), "{\"size\":%u}\n", (unsigned)req->content_len);
    httpd_resp_set_type(req, "application/json");
    return httpd_resp_sendstr(req, resp);
}

static const char *mime(const char *path)
{
    const char *dot = strrchr(path, '.');
    if (!dot) {
        return "application/octet-stream";
    }
    static const struct { const char *ext, *type; } T[] = {
        {".html", "text/html; charset=utf-8"}, {".js", "text/javascript; charset=utf-8"},
        {".mjs", "text/javascript; charset=utf-8"}, {".css", "text/css; charset=utf-8"},
        {".json", "application/json"}, {".wasm", "application/wasm"},
        {".svg", "image/svg+xml"}, {".png", "image/png"}, {".ico", "image/x-icon"},
        {".txt", "text/plain; charset=utf-8"}, {".c", "text/plain; charset=utf-8"},
        {".h", "text/plain; charset=utf-8"},
    };
    for (size_t i = 0; i < sizeof(T) / sizeof(T[0]); i++) {
        if (strcasecmp(dot, T[i].ext) == 0) {
            return T[i].type;
        }
    }
    return "application/octet-stream";
}

/* Send a file. ETag from size+mtime; 304 when the browser already has it. */
static esp_err_t send_file(httpd_req_t *req, const char *path, const char *type, bool gz)
{
    struct stat st;
    if (stat(path, &st) != 0) {
        return ESP_ERR_NOT_FOUND;
    }
    char etag[40], inm[40] = "";
    snprintf(etag, sizeof(etag), "\"%lx-%llx\"", (unsigned long)st.st_size, (long long)st.st_mtime);
    httpd_resp_set_hdr(req, "ETag", etag);
    httpd_resp_set_hdr(req, "Cache-Control", "no-cache");
    if (httpd_req_get_hdr_value_str(req, "If-None-Match", inm, sizeof(inm)) == ESP_OK &&
        strcmp(inm, etag) == 0) {
        httpd_resp_set_status(req, "304 Not Modified");
        return httpd_resp_send(req, NULL, 0);
    }
    FILE *f = fopen(path, "rb");
    char *buf = malloc(CHUNK);
    if (!f || !buf) {
        if (f) {
            fclose(f);
        }
        free(buf);
        send_err(req, "500 Internal Server Error", "cannot read file\n");
        return ESP_FAIL;
    }
    httpd_resp_set_type(req, type);
    if (gz) {
        httpd_resp_set_hdr(req, "Content-Encoding", "gzip");
    }
    esp_err_t err = ESP_OK;
    size_t n;
    while ((n = fread(buf, 1, CHUNK, f)) > 0) {
        if ((err = httpd_resp_send_chunk(req, buf, n)) != ESP_OK) {
            break;
        }
    }
    fclose(f);
    free(buf);
    if (err == ESP_OK) {
        err = httpd_resp_send_chunk(req, NULL, 0);
    }
    return err;
}

bool pf_files_have_ide(void)
{
    struct stat st;
    return stat(WWW_DIR "/index.html", &st) == 0 || stat(WWW_DIR "/index.html.gz", &st) == 0;
}

/* Static file from cpx/www. ESP_ERR_NOT_FOUND = nothing sent. */
esp_err_t pf_files_send_static(httpd_req_t *req, const char *rel)
{
    char path[PATH_MAX_], gzpath[PATH_MAX_ + 4], ae[64] = "";
    snprintf(path, sizeof(path), WWW_DIR "/%s", rel);
    snprintf(gzpath, sizeof(gzpath), "%s.gz", path);
    bool gz_ok = httpd_req_get_hdr_value_str(req, "Accept-Encoding", ae, sizeof(ae)) == ESP_OK &&
                 strstr(ae, "gzip");
    struct stat st;
    if (gz_ok && stat(gzpath, &st) == 0) {
        return send_file(req, gzpath, mime(path), true);
    }
    return send_file(req, path, mime(path), false);
}

/* ---- handlers ---- */

static esp_err_t h_static(httpd_req_t *req)
{
    char rel[100];
    if (!uri_rest(req->uri, "/", rel, sizeof(rel))) {
        return pf_web_not_found(req);
    }
    size_t n = strlen(rel);
    if (n == 0 || rel[n - 1] == '/') {
        strlcat(rel, "index.html", sizeof(rel));
    }
    if (!rel_path_ok(rel, 4)) {
        return pf_web_not_found(req);
    }
    esp_err_t err = pf_files_send_static(req, rel);
    return err == ESP_ERR_NOT_FOUND ? pf_web_not_found(req) : err;
}

static esp_err_t h_src_list(httpd_req_t *req)
{
    if (!pf_http_authorized(req)) {
        return ESP_OK;
    }
    httpd_resp_set_type(req, "application/json");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    httpd_resp_sendstr_chunk(req, "[");
    DIR *d = opendir(SRC_DIR);
    bool first = true;
    if (d) {
        struct dirent *e;
        while ((e = readdir(d)) != NULL) {
            if (e->d_type != DT_DIR || e->d_name[0] == '.' || !pf_app_name_valid(e->d_name)) {
                continue;
            }
            char item[96], sub[PATH_MAX_];
            snprintf(item, sizeof(item), "%s{\"name\":\"%s\",\"files\":[", first ? "" : ",", e->d_name);
            httpd_resp_sendstr_chunk(req, item);
            first = false;
            snprintf(sub, sizeof(sub), SRC_DIR "/%s", e->d_name);
            DIR *sd = opendir(sub);
            bool f1 = true;
            if (sd) {
                struct dirent *fe;
                while ((fe = readdir(sd)) != NULL) {
                    if (fe->d_type == DT_DIR || fe->d_name[0] == '.' || !rel_path_ok(fe->d_name, 1)) {
                        continue;
                    }
                    snprintf(item, sizeof(item), "%s\"%s\"", f1 ? "" : ",", fe->d_name);
                    httpd_resp_sendstr_chunk(req, item);
                    f1 = false;
                }
                closedir(sd);
            }
            httpd_resp_sendstr_chunk(req, "]}");
        }
        closedir(d);
    }
    httpd_resp_sendstr_chunk(req, "]\n");
    return httpd_resp_sendstr_chunk(req, NULL);
}

/* /src/<app>/<file>: app must be a valid app name, file one segment */
static bool src_path(httpd_req_t *req, char *out, size_t max)
{
    char rel[100];
    if (!uri_rest(req->uri, "/src/", rel, sizeof(rel)) || !rel_path_ok(rel, 2)) {
        return false;
    }
    char *slash = strchr(rel, '/');
    if (!slash) {
        return false;
    }
    *slash = '\0';
    if (!pf_app_name_valid(rel)) {
        return false;
    }
    snprintf(out, max, SRC_DIR "/%s/%s", rel, slash + 1);
    return true;
}

static esp_err_t h_src_get(httpd_req_t *req)
{
    if (!pf_http_authorized(req)) {
        return ESP_OK;
    }
    char path[PATH_MAX_];
    if (!src_path(req, path, sizeof(path))) {
        return send_err(req, "400 Bad Request", "bad path: /src/<app>/<file>\n");
    }
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    if (send_file(req, path, "text/plain; charset=utf-8", false) == ESP_ERR_NOT_FOUND) {
        return send_err(req, "404 Not Found", "no such file\n");
    }
    return ESP_OK;
}

static esp_err_t h_src_put(httpd_req_t *req)
{
    if (!pf_http_authorized(req)) {
        return ESP_OK;
    }
    char path[PATH_MAX_];
    if (!src_path(req, path, sizeof(path))) {
        return send_err(req, "400 Bad Request", "bad path: /src/<app>/<file>\n");
    }
    return receive_file(req, path, SRC_MAX);
}

static esp_err_t h_www_put(httpd_req_t *req)
{
    if (!pf_http_authorized(req)) {
        return ESP_OK;
    }
    char rel[100], path[PATH_MAX_];
    if (!uri_rest(req->uri, "/www/", rel, sizeof(rel)) || !rel_path_ok(rel, 4)) {
        return send_err(req, "400 Bad Request", "bad path\n");
    }
    snprintf(path, sizeof(path), WWW_DIR "/%s", rel);
    return receive_file(req, path, WWW_MAX);
}

static esp_err_t h_stop(httpd_req_t *req)
{
    if (!pf_http_authorized(req)) {
        return ESP_OK;
    }
    pf_runner_request_stop();
    httpd_resp_set_type(req, "application/json");
    return httpd_resp_sendstr(req, "{\"ok\":true}\n");
}

void pf_files_register(httpd_handle_t srv)
{
    const httpd_uri_t uris[] = {
        {.uri = "/stop",   .method = HTTP_POST, .handler = h_stop},
        {.uri = "/src",    .method = HTTP_GET,  .handler = h_src_list},
        {.uri = "/src/*",  .method = HTTP_GET,  .handler = h_src_get},
        {.uri = "/src/*",  .method = HTTP_PUT,  .handler = h_src_put},
        {.uri = "/www/*",  .method = HTTP_PUT,  .handler = h_www_put},
        {.uri = "/*",      .method = HTTP_GET,  .handler = h_static},   /* last */
    };
    for (size_t i = 0; i < sizeof(uris) / sizeof(uris[0]); i++) {
        httpd_register_uri_handler(srv, &uris[i]);
    }
}
