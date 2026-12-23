/*
 * The device's settings (NVS namespace "cide") copied to the SD card, so they come back
 * after the firmware was replaced and installed again (another firmware may wipe NVS; the
 * SD card stays). File: CardputerIDE/device-settings.txt, one setting a line:
 *     <type> <key> <value>          type: u8 i8 u16 i16 u32 i32 u64 i64 str blob
 * str values are %-escaped, blobs are hex. It holds the Wi-Fi passwords in plain text;
 * the web password and one-boot flags are left out.
 *
 *   settings_backup_restore()  at boot, before anything reads NVS: when the device has no
 *                              settings at all and the file is there, they are put back
 *   settings_backup_start()    every 30 s: if a setting changed, the file is written again
 */
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include "esp_log.h"
#include "nvs.h"
#include "nvs_flash.h"
#include "pf_board.h"
#include "settings_backup.h"

#define NS        "cide"
#define FILE_PATH "/sdcard/CardputerIDE/device-settings.txt"
#define TMP_PATH  FILE_PATH ".tmp"

static const char *TAG = "settings";

/* not copied: the web password, and flags meant for a single boot */
static bool skipped(const char *key)
{
    /* apps' settings live in CardputerIDE/config/ since 0.24 (app_cfg.c);
       a backup written by 0.23 must not bring them back into NVS */
    static const char *const SKIP[] = {"webpass", "drive_boot", "usb_once",
                                       "apps_layout", "clock12", "world", "log_cfg", "msg_name",
                                       "msg_room", "msg_ch", "synth_vol", "ir_rx_pin"};
    for (size_t i = 0; i < sizeof(SKIP) / sizeof(SKIP[0]); i++) {
        if (!strcmp(key, SKIP[i])) {
            return true;
        }
    }
    return false;
}

static const struct {
    nvs_type_t t;
    const char *name;
} TYPES[] = {
    {NVS_TYPE_U8, "u8"}, {NVS_TYPE_I8, "i8"}, {NVS_TYPE_U16, "u16"}, {NVS_TYPE_I16, "i16"},
    {NVS_TYPE_U32, "u32"}, {NVS_TYPE_I32, "i32"}, {NVS_TYPE_U64, "u64"}, {NVS_TYPE_I64, "i64"},
    {NVS_TYPE_STR, "str"}, {NVS_TYPE_BLOB, "blob"},
};

static const char *type_name(nvs_type_t t)
{
    for (size_t i = 0; i < sizeof(TYPES) / sizeof(TYPES[0]); i++) {
        if (TYPES[i].t == t) {
            return TYPES[i].name;
        }
    }
    return NULL;
}

/* ---------- writing ---------- */

/* one setting as text (value only); false if it can't be read */
static bool value_text(nvs_handle_t h, const char *key, nvs_type_t t, char *out, size_t n)
{
    switch (t) {
    case NVS_TYPE_U8: { uint8_t v; if (nvs_get_u8(h, key, &v)) return false; snprintf(out, n, "%u", v); return true; }
    case NVS_TYPE_I8: { int8_t v; if (nvs_get_i8(h, key, &v)) return false; snprintf(out, n, "%d", v); return true; }
    case NVS_TYPE_U16: { uint16_t v; if (nvs_get_u16(h, key, &v)) return false; snprintf(out, n, "%u", v); return true; }
    case NVS_TYPE_I16: { int16_t v; if (nvs_get_i16(h, key, &v)) return false; snprintf(out, n, "%d", v); return true; }
    case NVS_TYPE_U32: { uint32_t v; if (nvs_get_u32(h, key, &v)) return false; snprintf(out, n, "%lu", (unsigned long)v); return true; }
    case NVS_TYPE_I32: { int32_t v; if (nvs_get_i32(h, key, &v)) return false; snprintf(out, n, "%ld", (long)v); return true; }
    case NVS_TYPE_U64: { uint64_t v; if (nvs_get_u64(h, key, &v)) return false; snprintf(out, n, "%llu", (unsigned long long)v); return true; }
    case NVS_TYPE_I64: { int64_t v; if (nvs_get_i64(h, key, &v)) return false; snprintf(out, n, "%lld", (long long)v); return true; }
    case NVS_TYPE_STR: {
        size_t len = 0;
        if (nvs_get_str(h, key, NULL, &len) || len > 512) {
            return false;
        }
        char *s = malloc(len);
        if (!s || nvs_get_str(h, key, s, &len)) {
            free(s);
            return false;
        }
        size_t o = 0;
        for (size_t i = 0; s[i] && o + 4 < n; i++) {
            unsigned char c = (unsigned char)s[i];
            if (c > ' ' && c < 0x7F && c != '%') {
                out[o++] = (char)c;
            } else {
                o += snprintf(out + o, n - o, "%%%02X", c);   /* spaces, %, anything odd */
            }
        }
        out[o] = 0;
        free(s);
        return true;
    }
    case NVS_TYPE_BLOB: {
        size_t len = 0;
        if (nvs_get_blob(h, key, NULL, &len) || len * 2 + 1 > n) {
            return false;
        }
        uint8_t *b = malloc(len ? len : 1);
        if (!b || nvs_get_blob(h, key, b, &len)) {
            free(b);
            return false;
        }
        for (size_t i = 0; i < len; i++) {
            snprintf(out + i * 2, 3, "%02x", b[i]);
        }
        out[len * 2] = 0;
        free(b);
        return true;
    }
    default:
        return false;
    }
}

/* every setting through fn(type, key, value) in NVS order; returns how many */
static int each_setting(void (*fn)(const char *type, const char *key, const char *val, void *ctx), void *ctx)
{
    nvs_handle_t h;
    if (nvs_open(NS, NVS_READONLY, &h) != ESP_OK) {
        return 0;
    }
    int n = 0;
    char *val = malloc(1100);
    nvs_iterator_t it = NULL;
    esp_err_t e = val ? nvs_entry_find(NVS_DEFAULT_PART_NAME, NS, NVS_TYPE_ANY, &it) : ESP_ERR_NO_MEM;
    while (e == ESP_OK) {
        nvs_entry_info_t info;
        nvs_entry_info(it, &info);
        const char *tn = type_name(info.type);
        if (tn && !skipped(info.key) && value_text(h, info.key, info.type, val, 1100)) {
            fn(tn, info.key, val, ctx);
            n++;
        }
        e = nvs_entry_next(&it);
    }
    nvs_release_iterator(it);
    free(val);
    nvs_close(h);
    return n;
}

static void hash_one(const char *type, const char *key, const char *val, void *ctx)
{
    uint32_t *h = ctx;
    for (const char *p[] = {type, key, val}, **q = p; q < p + 3; q++) {
        for (const char *c = *q; *c; c++) {
            *h = (*h ^ (uint8_t)*c) * 16777619u;
        }
        *h = (*h ^ 0xFF) * 16777619u;
    }
}

static void write_one(const char *type, const char *key, const char *val, void *ctx)
{
    fprintf((FILE *)ctx, "%s %s %s\n", type, key, val);
}

static uint32_t s_saved_hash;

static void backup_now(void)
{
    uint32_t h = 2166136261u;
    int n = each_setting(hash_one, &h);
    if (!n || h == s_saved_hash) {
        return;                         /* nothing, or nothing new */
    }
    FILE *f = fopen(TMP_PATH, "w");
    if (!f) {
        return;                         /* no card (or it is a USB drive now): next time */
    }
    fprintf(f, "# CardputerIDE device settings, written by the Cardputer when they change.\n"
               "# After the firmware is installed again, they come back from here by themselves.\n"
               "# It holds your Wi-Fi passwords in plain text: keep this card to yourself,\n"
               "# or delete this file (the Cardputer writes it again after the next change).\n");
    each_setting(write_one, f);
    bool ok = !ferror(f);
    ok = fclose(f) == 0 && ok;
    if (ok) {
        remove(FILE_PATH);              /* FAT rename does not replace */
        ok = rename(TMP_PATH, FILE_PATH) == 0;
    }
    if (ok) {
        s_saved_hash = h;
        ESP_LOGI(TAG, "%d settings backed up to the SD card", n);
    } else {
        remove(TMP_PATH);
    }
}

static void poll(void)
{
    backup_now();
}

void settings_backup_start(void)
{
    backup_now();
    pf_board_add_poll(poll, 30000);
}

/* ---------- restoring ---------- */

static int hexv(char c)
{
    return isdigit((unsigned char)c) ? c - '0' : isxdigit((unsigned char)c) ? (tolower((unsigned char)c) - 'a' + 10) : -1;
}

static bool restore_line(nvs_handle_t h, char *line)
{
    char *type = strtok(line, " \r\n"), *key = strtok(NULL, " \r\n"), *val = strtok(NULL, "\r\n");
    if (!type || !key || type[0] == '#' || strlen(key) > 15 || skipped(key)) {
        return false;
    }
    if (!val) {
        val = "";
    }
    esp_err_t e = ESP_FAIL;
    if (!strcmp(type, "u8")) e = nvs_set_u8(h, key, (uint8_t)strtoul(val, NULL, 10));
    else if (!strcmp(type, "i8")) e = nvs_set_i8(h, key, (int8_t)strtol(val, NULL, 10));
    else if (!strcmp(type, "u16")) e = nvs_set_u16(h, key, (uint16_t)strtoul(val, NULL, 10));
    else if (!strcmp(type, "i16")) e = nvs_set_i16(h, key, (int16_t)strtol(val, NULL, 10));
    else if (!strcmp(type, "u32")) e = nvs_set_u32(h, key, (uint32_t)strtoul(val, NULL, 10));
    else if (!strcmp(type, "i32")) e = nvs_set_i32(h, key, (int32_t)strtol(val, NULL, 10));
    else if (!strcmp(type, "u64")) e = nvs_set_u64(h, key, strtoull(val, NULL, 10));
    else if (!strcmp(type, "i64")) e = nvs_set_i64(h, key, strtoll(val, NULL, 10));
    else if (!strcmp(type, "str")) {
        char *o = val;                  /* un-escape in place */
        for (char *p = val; *p; p++) {
            if (*p == '%' && hexv(p[1]) >= 0 && hexv(p[2]) >= 0) {
                *o++ = (char)(hexv(p[1]) * 16 + hexv(p[2]));
                p += 2;
            } else {
                *o++ = *p;
            }
        }
        *o = 0;
        e = nvs_set_str(h, key, val);
    } else if (!strcmp(type, "blob")) {
        size_t n = strlen(val) / 2;
        uint8_t *b = malloc(n ? n : 1);
        bool ok = b != NULL;
        for (size_t i = 0; ok && i < n; i++) {
            int a = hexv(val[2 * i]), c = hexv(val[2 * i + 1]);
            ok = a >= 0 && c >= 0;
            if (ok) {
                b[i] = (uint8_t)(a * 16 + c);
            }
        }
        e = ok ? nvs_set_blob(h, key, b, n) : ESP_FAIL;
        free(b);
    }
    return e == ESP_OK;
}

bool settings_nvs_start(bool *reset)
{
    *reset = false;
    esp_err_t e = nvs_flash_init();
    if (e == ESP_ERR_NVS_NO_FREE_PAGES || e == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        /* what is in it can't be used (written by another firmware, or full): start empty,
         * settings_backup_restore() brings the copy from the SD card back */
        ESP_LOGW(TAG, "NVS can't be read (%s): erasing it", esp_err_to_name(e));
        *reset = true;
        e = nvs_flash_erase();
        if (e == ESP_OK) {
            e = nvs_flash_init();
        }
    }
    if (e != ESP_OK) {
        ESP_LOGE(TAG, "NVS unavailable (%s): settings will not be kept", esp_err_to_name(e));
    }
    return e == ESP_OK;
}

int settings_backup_restore(void)
{
    if (nvs_flash_init() != ESP_OK) {
        return 0;                       /* settings_nvs_start said why */
    }
    nvs_iterator_t it = NULL;
    bool has_any = nvs_entry_find(NVS_DEFAULT_PART_NAME, NS, NVS_TYPE_ANY, &it) == ESP_OK;
    nvs_release_iterator(it);
    if (has_any) {
        return 0;                       /* the device has its settings: leave them */
    }
    FILE *f = fopen(FILE_PATH, "r");
    if (!f) {
        return 0;
    }
    nvs_handle_t h;
    if (nvs_open(NS, NVS_READWRITE, &h) != ESP_OK) {
        fclose(f);
        return 0;
    }
    char *line = malloc(1200);
    int n = 0;
    while (line && fgets(line, 1200, f)) {
        n += restore_line(h, line);
    }
    free(line);
    fclose(f);
    nvs_commit(h);
    nvs_close(h);
    ESP_LOGW(TAG, "the device had no settings: %d restored from the SD card", n);
    return n;
}
