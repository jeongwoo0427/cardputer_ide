/* App settings on the SD card: see app_cfg.h. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include "esp_log.h"
#include "nvs.h"
#include "app_cfg.h"

#ifndef CFG_ROOT
#define CFG_ROOT "/sdcard/CardputerIDE"
#endif
#define CFG_DIR  CFG_ROOT "/config"
#define FILE_MAX 8192

static const char *TAG = "appcfg";

static void path_of(const char *app, char *out, size_t n, bool tmp)
{
    snprintf(out, n, CFG_DIR "/%s.txt%s", app, tmp ? ".tmp" : "");
}

/* the whole file, or NULL */
static char *read_all(const char *app)
{
    char path[80];
    path_of(app, path, sizeof(path), false);
    FILE *f = fopen(path, "r");
    if (!f) {
        return NULL;
    }
    char *s = malloc(FILE_MAX);
    size_t n = s ? fread(s, 1, FILE_MAX - 1, f) : 0;
    fclose(f);
    if (s) {
        s[n] = 0;
    }
    return s;
}

/* "key = value" -> the start of the value in line, NULL if it is another key */
static const char *match(const char *line, size_t len, const char *key)
{
    size_t kl = strlen(key);
    while (len && (*line == ' ' || *line == '\t')) {
        line++, len--;
    }
    if (len <= kl || strncmp(line, key, kl)) {
        return NULL;
    }
    const char *p = line + kl;
    while (p < line + len && (*p == ' ' || *p == '\t')) {
        p++;
    }
    if (p >= line + len || *p != '=') {
        return NULL;
    }
    p++;
    while (p < line + len && (*p == ' ' || *p == '\t')) {
        p++;
    }
    return p;
}

bool appcfg_get(const char *app, const char *key, char *out, size_t n)
{
    char *s = read_all(app);
    bool found = false;
    for (char *p = s; p && *p && !found;) {
        size_t l = strcspn(p, "\r\n");
        const char *v = p[0] == '#' ? NULL : match(p, l, key);
        if (v) {
            size_t vl = l - (size_t)(v - p);
            while (vl && (v[vl - 1] == ' ' || v[vl - 1] == '\t')) {
                vl--;
            }
            snprintf(out, n, "%.*s", (int)vl, v);
            found = true;
        }
        p += l;
        p += strspn(p, "\r\n");
    }
    free(s);
    return found;
}

int appcfg_get_int(const char *app, const char *key, int def)
{
    char v[24];
    char *end;
    if (!appcfg_get(app, key, v, sizeof(v))) {
        return def;
    }
    long x = strtol(v, &end, 10);
    return end == v ? def : (int)x;
}

bool appcfg_set(const char *app, const char *key, const char *val)
{
    mkdir(CFG_ROOT, 0775);
    mkdir(CFG_DIR, 0775);
    char *old = read_all(app);
    char path[80], tmp[80];
    path_of(app, path, sizeof(path), false);
    path_of(app, tmp, sizeof(tmp), true);
    FILE *f = fopen(tmp, "w");
    if (!f) {
        free(old);
        return false;
    }
    bool written = false;
    if (!old) {
        fprintf(f, "# CardputerIDE: settings of %s (the Cardputer writes this file)\n", app);
    }
    for (char *p = old; p && *p;) {
        size_t l = strcspn(p, "\r\n");
        if (p[0] != '#' && match(p, l, key)) {
            if (!written) {
                fprintf(f, "%s = %s\n", key, val);      /* the line, in its place */
                written = true;
            }
        } else if (l) {
            fprintf(f, "%.*s\n", (int)l, p);
        }
        p += l;
        p += strspn(p, "\r\n");
    }
    if (!written) {
        fprintf(f, "%s = %s\n", key, val);
    }
    free(old);
    bool ok = !ferror(f);
    ok = fclose(f) == 0 && ok;
    if (ok) {
        remove(path);                                   /* FAT rename does not replace */
        ok = rename(tmp, path) == 0;
    }
    if (!ok) {
        remove(tmp);
    }
    return ok;
}

bool appcfg_set_int(const char *app, const char *key, int v)
{
    char s[16];
    snprintf(s, sizeof(s), "%d", v);
    return appcfg_set(app, key, s);
}

/* ---------- from NVS (before 0.24) ---------- */

static bool nvs_str(nvs_handle_t h, const char *key, char *out, size_t n)
{
    size_t len = n;
    return nvs_get_str(h, key, out, &len) == ESP_OK;
}

void appcfg_migrate(void)
{
    nvs_handle_t h;
    if (nvs_open("cide", NVS_READWRITE, &h) != ESP_OK) {
        return;
    }
    int moved = 0;
    char *s = malloc(1600);
    uint8_t u8;
    int8_t i8;
    /* each one is erased from NVS only once it is on the card */
#define DONE(ok, key) do { if (ok) { nvs_erase_key(h, key); moved++; } } while (0)
    if (s && nvs_str(h, "apps_layout", s, 1600)) {
        /* "S:a,b\nU:c\nP:Sx,Uy" -> system / mine / pins */
        bool ok = true;
        static const char *const KEYS[] = {"system", "mine", "pins"};
        static const char TAGS[] = "SUP";
        for (int i = 0; i < 3; i++) {
            for (char *p = s; *p;) {
                size_t l = strcspn(p, "\n");
                if (p[0] == TAGS[i] && p[1] == ':') {
                    char save = p[l];
                    p[l] = 0;
                    ok = appcfg_set("apps", KEYS[i], p + 2) && ok;
                    p[l] = save;
                }
                p += l + (p[l] == '\n');
            }
        }
        DONE(ok, "apps_layout");
    }
    if (nvs_get_u8(h, "clock12", &u8) == ESP_OK) {
        DONE(appcfg_set_int("clock", "hour12", u8), "clock12");
    }
    if (s && nvs_str(h, "world", s, 200)) {
        DONE(appcfg_set("clock", "cities", s), "world");
    }
    if (s && nvs_str(h, "msg_name", s, 32)) {
        DONE(appcfg_set("messenger", "name", s), "msg_name");
    }
    if (s && nvs_str(h, "msg_room", s, 32)) {
        DONE(appcfg_set("messenger", "room", s), "msg_room");
    }
    if (nvs_get_u8(h, "msg_ch", &u8) == ESP_OK) {
        DONE(appcfg_set_int("messenger", "channel", u8), "msg_ch");
    }
    if (nvs_get_u8(h, "synth_vol", &u8) == ESP_OK) {
        DONE(true, "synth_vol");                /* one volume for everything since 0.25 (pf_volume) */
    }
    if (nvs_get_i8(h, "ir_rx_pin", &i8) == ESP_OK) {
        DONE(appcfg_set_int("remote", "rx_pin", i8), "ir_rx_pin");
    }
    /* the Logger's old blob: {on[5], grove, every} */
    uint8_t blob[7];
    size_t bl = sizeof(blob);
    if (nvs_get_blob(h, "log_cfg", blob, &bl) == ESP_OK && bl == sizeof(blob)) {
        static const char *const ON[] = {"battery", "chip", "motion", "sound", "wifi"};
        static const char *const GROVE[] = {"off", "env", "volts"};
        static const int EVERY[] = {100, 250, 500, 1000, 2000, 5000, 10000, 30000, 60000, 300000, 600000};
        bool ok = true;
        for (int i = 0; i < 5; i++) {
            ok = appcfg_set("logger", ON[i], blob[i] ? "on" : "off") && ok;
        }
        ok = appcfg_set("logger", "grove", GROVE[blob[5] < 3 ? blob[5] : 0]) && ok;
        ok = appcfg_set_int("logger", "every_ms", EVERY[blob[6] < 11 ? blob[6] : 3]) && ok;
        DONE(ok, "log_cfg");
    }
#undef DONE
    free(s);
    if (moved) {
        nvs_commit(h);
        ESP_LOGI(TAG, "%d app settings moved from NVS to the SD card", moved);
    }
    nvs_close(h);
}
