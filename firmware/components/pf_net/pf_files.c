/*
 * Generic file access for the web side (P6+). The web IDE and its future
 * features live on the SD card and use only this API, so they can grow
 * without new firmware. Root: the whole SD card (the IDE asks before it
 * deletes anything outside CardputerIDE/).
 *
 *   GET    /fs/<path>             file content, or a folder listing (JSON):
 *                                 [{"name":..,"dir":true|false,"size":N}]
 *   GET    /fs                    listing of the SD card root
 *   PUT    /fs/<path>             write a file (folders are created)
 *   PUT    /fs/<path>?mkdir=1     create a folder
 *   DELETE /fs/<path>             delete a file, or an empty folder
 *                                 (?recursive=1 for a whole folder)
 *   POST   /fs/<path>?to=<path>   rename / move
 *   POST   /stop                  stop the running app
 *   GET    /<path>                static file from CardputerIDE/www (index.html for
 *                                 "/"); <path>.gz is sent gzip-encoded
 *
 * /fs paths are URL-encoded; any name FAT allows (spaces, UTF-8) except
 * "." / ".." segments. Static IDE files keep the strict rule below.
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

#define FS_ROOT   "/sdcard"
#define WWW_DIR   "/sdcard/CardputerIDE/www"
#define CHUNK     4096
#define FILE_MAX  (2 * 1024 * 1024)
#define FS_DEPTH  12
#define REL_MAX   200
#define PATH_MAX_ 220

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

/* %XX and '+' decoding, in place. false on a bad escape or a NUL byte. */
static bool url_decode(char *s)
{
    char *o = s;
    for (; *s; s++) {
        if (*s == '%') {
            int hi, lo;
            if (sscanf(s + 1, "%1x%1x", &hi, &lo) != 2) {
                return false;
            }
            char c = (char)(hi * 16 + lo);
            if (c == '\0') {
                return false;
            }
            *o++ = c;
            s += 2;
        } else {
            *o++ = *s == '+' ? ' ' : *s;
        }
    }
    *o = '\0';
    return true;
}

/* A decoded /fs path: segments FAT accepts, no "." / ".." */
static bool fs_rel_ok(const char *p)
{
    size_t n = strlen(p);
    if (n == 0 || n > REL_MAX) {
        return false;
    }
    int depth = 0;
    const char *seg = p;
    for (const char *c = p;; c++) {
        if (*c == '/' || *c == '\0') {
            size_t len = c - seg;
            if (len == 0 || (len == 1 && seg[0] == '.') || (len == 2 && seg[0] == '.' && seg[1] == '.') ||
                ++depth > FS_DEPTH) {
                return false;
            }
            if (*c == '\0') {
                return true;
            }
            seg = c + 1;
        } else if ((unsigned char)*c < 0x20 || strchr("\\:*?\"<>|", *c)) {
            return false;
        }
    }
}

/* Append s as a JSON string body (no quotes) to out. */
static void json_esc(char *out, size_t max, const char *s)
{
    size_t n = strlen(out);
    for (; *s && n + 7 < max; s++) {
        unsigned char c = (unsigned char)*s;
        if (c == '"' || c == '\\') {
            out[n++] = '\\';
            out[n++] = c;
        } else if (c < 0x20) {
            n += snprintf(out + n, max - n, "\\u%04x", c);
        } else {
            out[n++] = c;
        }
    }
    out[n] = '\0';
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
        {".h", "text/plain; charset=utf-8"}, {".py", "text/plain; charset=utf-8"},
        {".md", "text/markdown; charset=utf-8"},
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

/* Static file from CardputerIDE/www. ESP_ERR_NOT_FOUND = nothing sent. */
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

/* "/fs/<rel>" -> absolute path; rel "" = the root. */
static bool fs_path(httpd_req_t *req, char *out, size_t max, char *rel_out, size_t rel_max)
{
    char rel[REL_MAX * 3 + 1];
    if (strcmp(req->uri, "/fs") == 0 || strncmp(req->uri, "/fs?", 4) == 0) {
        rel[0] = '\0';
    } else if (!uri_rest(req->uri, "/fs/", rel, sizeof(rel)) || !url_decode(rel)) {
        return false;
    }
    size_t n = strlen(rel);
    if (n && rel[n - 1] == '/') {
        rel[--n] = '\0';
    }
    if (n && !fs_rel_ok(rel)) {
        return false;
    }
    snprintf(out, max, n ? FS_ROOT "/%s" : FS_ROOT, rel);
    if (rel_out) {
        strlcpy(rel_out, rel, rel_max);
    }
    return true;
}

static bool query_flag(httpd_req_t *req, const char *key, char *val, size_t max)
{
    char q[REL_MAX * 3 + 16];
    return httpd_req_get_url_query_str(req, q, sizeof(q)) == ESP_OK &&
           httpd_query_key_value(q, key, val, max) == ESP_OK && url_decode(val);
}

static esp_err_t send_listing(httpd_req_t *req, const char *dir)
{
    DIR *d = opendir(dir);
    if (!d) {
        return send_err(req, "404 Not Found", "no such folder\n");
    }
    httpd_resp_set_type(req, "application/json");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    httpd_resp_sendstr_chunk(req, "[");
    bool first = true;
    struct dirent *e;
    while ((e = readdir(d)) != NULL) {
        if (strcmp(e->d_name, ".") == 0 || strcmp(e->d_name, "..") == 0) {
            continue;
        }
        char full[PATH_MAX_ + 260], item[600];
        snprintf(full, sizeof(full), "%s/%s", dir, e->d_name);
        struct stat st;
        bool is_dir = e->d_type == DT_DIR;
        long size = (!is_dir && stat(full, &st) == 0) ? (long)st.st_size : 0;
        snprintf(item, sizeof(item), "%s{\"name\":\"", first ? "" : ",");
        json_esc(item, sizeof(item), e->d_name);
        snprintf(item + strlen(item), sizeof(item) - strlen(item), "\",\"dir\":%s,\"size\":%ld}",
                 is_dir ? "true" : "false", size);
        httpd_resp_sendstr_chunk(req, item);
        first = false;
    }
    closedir(d);
    httpd_resp_sendstr_chunk(req, "]\n");
    return httpd_resp_sendstr_chunk(req, NULL);
}

static esp_err_t h_fs_get(httpd_req_t *req)
{
    if (!pf_http_authorized(req)) {
        return ESP_OK;
    }
    char path[PATH_MAX_];
    if (!fs_path(req, path, sizeof(path), NULL, 0)) {
        return send_err(req, "400 Bad Request", "bad path\n");
    }
    struct stat st;
    if (stat(path, &st) != 0) {
        return send_err(req, "404 Not Found", "not found\n");
    }
    if (S_ISDIR(st.st_mode)) {
        return send_listing(req, path);
    }
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    const char *type = mime(path);
    if (strcmp(type, "application/octet-stream") == 0) {
        type = "text/plain; charset=utf-8";   /* sources: .py, .md, ... */
    }
    return send_file(req, path, type, false);
}

static esp_err_t h_fs_put(httpd_req_t *req)
{
    if (!pf_http_authorized(req)) {
        return ESP_OK;
    }
    char path[PATH_MAX_], rel[REL_MAX + 1], mk[4] = "";
    if (!fs_path(req, path, sizeof(path), rel, sizeof(rel)) || !rel[0]) {
        return send_err(req, "400 Bad Request", "bad path\n");
    }
    if (query_flag(req, "mkdir", mk, sizeof(mk)) && mk[0] == '1') {   /* PUT /fs/<dir>?mkdir=1 */
        char tmp[PATH_MAX_ + 2];
        snprintf(tmp, sizeof(tmp), "%s/x", path);
        mkdirs_for(tmp);
        httpd_resp_set_type(req, "application/json");
        return httpd_resp_sendstr(req, "{\"ok\":true}\n");
    }
    return receive_file(req, path, FILE_MAX);
}

/* rm -r, depth-limited by the path rules */
static int remove_tree(const char *path)
{
    struct stat st;
    if (stat(path, &st) != 0) {
        return -1;
    }
    if (!S_ISDIR(st.st_mode)) {
        return unlink(path);
    }
    DIR *d = opendir(path);
    if (d) {
        struct dirent *e;
        while ((e = readdir(d)) != NULL) {
            if (strcmp(e->d_name, ".") == 0 || strcmp(e->d_name, "..") == 0) {
                continue;
            }
            char sub[PATH_MAX_ + 260];
            snprintf(sub, sizeof(sub), "%s/%s", path, e->d_name);
            remove_tree(sub);
        }
        closedir(d);
    }
    return rmdir(path);
}

static esp_err_t h_fs_delete(httpd_req_t *req)
{
    if (!pf_http_authorized(req)) {
        return ESP_OK;
    }
    char path[PATH_MAX_], rel[REL_MAX + 1], rec[4] = "";
    if (!fs_path(req, path, sizeof(path), rel, sizeof(rel)) || !rel[0]) {
        return send_err(req, "400 Bad Request", "bad path (the root cannot be deleted)\n");
    }
    struct stat st;
    if (stat(path, &st) != 0) {
        return send_err(req, "404 Not Found", "not found\n");
    }
    int rc;
    if (S_ISDIR(st.st_mode)) {
        rc = query_flag(req, "recursive", rec, sizeof(rec)) && rec[0] == '1' ? remove_tree(path) : rmdir(path);
    } else {
        rc = unlink(path);
    }
    if (rc != 0) {
        return send_err(req, "409 Conflict", S_ISDIR(st.st_mode) ? "folder not empty (use ?recursive=1)\n"
                                                                  : "cannot delete\n");
    }
    ESP_LOGI(TAG, "deleted %s", path);
    httpd_resp_set_type(req, "application/json");
    return httpd_resp_sendstr(req, "{\"ok\":true}\n");
}

static esp_err_t h_fs_post(httpd_req_t *req)
{
    if (!pf_http_authorized(req)) {
        return ESP_OK;
    }
    char path[PATH_MAX_], rel[REL_MAX + 1], to[REL_MAX * 3 + 1], dst[PATH_MAX_];
    if (!fs_path(req, path, sizeof(path), rel, sizeof(rel)) || !rel[0] ||
        !query_flag(req, "to", to, sizeof(to)) || !fs_rel_ok(to)) {
        return send_err(req, "400 Bad Request", "use POST /fs/<path>?to=<new path>\n");
    }
    snprintf(dst, sizeof(dst), FS_ROOT "/%s", to);
    struct stat st;
    if (stat(dst, &st) == 0) {
        return send_err(req, "409 Conflict", "target exists\n");
    }
    mkdirs_for(dst);
    if (rename(path, dst) != 0) {
        return send_err(req, "404 Not Found", "rename failed\n");
    }
    ESP_LOGI(TAG, "renamed %s -> %s", path, dst);
    httpd_resp_set_type(req, "application/json");
    return httpd_resp_sendstr(req, "{\"ok\":true}\n");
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
        {.uri = "/stop",   .method = HTTP_POST,   .handler = h_stop},
        {.uri = "/fs",     .method = HTTP_GET,    .handler = h_fs_get},
        {.uri = "/fs/*",   .method = HTTP_GET,    .handler = h_fs_get},
        {.uri = "/fs/*",   .method = HTTP_PUT,    .handler = h_fs_put},
        {.uri = "/fs/*",   .method = HTTP_DELETE, .handler = h_fs_delete},
        {.uri = "/fs/*",   .method = HTTP_POST,   .handler = h_fs_post},
        {.uri = "/*",      .method = HTTP_GET,    .handler = h_static},   /* last */
    };
    for (size_t i = 0; i < sizeof(uris) / sizeof(uris[0]); i++) {
        httpd_register_uri_handler(srv, &uris[i]);
    }
}
