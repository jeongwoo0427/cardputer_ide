/*
 * Remote (home screen): IR remotes made of learned buttons.
 *
 * Each remote is a text file in CardputerIDE/remotes/<name>.txt, one button a line:
 *     <name> TAB nec TAB <address hex> TAB <command hex>
 *     <name> TAB raw TAB <carrier Hz> TAB <mark>,<space>,<mark>,... (microseconds)
 * Buttons are sent from the IR LED (G44). Learning reads a remote's button with an IR
 * receiver module (VS1838B, TSOP38238, M5Stack IR unit...) on a free pin, chosen on the
 * Remote screen; NEC frames are kept as address + command, anything else as raw timings.
 * The RMT channels are freed when the screen closes (pf_app_parts_reset).
 */
#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "nvs.h"
#include "pf_appapi.h"
#include "ui_priv.h"

#define REMOTE_DIR  "/sdcard/CardputerIDE/remotes"
#define MAX_REMOTES 32
#define MAX_BUTTONS 48
#define MAX_RAW     255
#define NAME_LEN    24

typedef struct {
    char name[NAME_LEN];
    bool raw;
    uint16_t addr;
    uint8_t cmd;
    uint32_t carrier;
    uint16_t n;
    uint16_t *t;              /* raw timings (malloc) */
} ir_button_t;

static ir_button_t *s_btn;    /* the open remote's buttons */
static int s_nbtn;

static const int PINS[] = {1, 2, 3, 4, 5, 6, 13, 15};
#define NPINS ((int)(sizeof(PINS) / sizeof(PINS[0])))

/* ---- receiver pin, kept in NVS ---- */

static int rx_pin(void)
{
    nvs_handle_t h;
    int8_t v = 1;
    if (nvs_open("cide", NVS_READONLY, &h) == ESP_OK) {
        nvs_get_i8(h, "ir_rx_pin", &v);
        nvs_close(h);
    }
    return v;
}

static void set_rx_pin(int pin)
{
    nvs_handle_t h;
    if (nvs_open("cide", NVS_READWRITE, &h) == ESP_OK) {
        nvs_set_i8(h, "ir_rx_pin", (int8_t)pin);
        nvs_commit(h);
        nvs_close(h);
    }
}

/* ---- files ---- */

static bool name_ok(const char *s)
{
    if (!s[0] || s[0] == '.' || strlen(s) >= NAME_LEN) {
        return false;
    }
    for (; *s; s++) {
        if (strchr("/\\:*?\"<>|\t", *s) || (unsigned char)*s < 0x20) {
            return false;
        }
    }
    return true;
}

static void remote_path(char *out, size_t n, const char *remote)
{
    snprintf(out, n, REMOTE_DIR "/%s.txt", remote);
}

static void free_buttons(void)
{
    for (int i = 0; i < s_nbtn; i++) {
        free(s_btn[i].t);
    }
    free(s_btn);
    s_btn = NULL;
    s_nbtn = 0;
}

static bool load(const char *remote)
{
    free_buttons();
    s_btn = calloc(MAX_BUTTONS, sizeof(ir_button_t));
    char path[96];
    remote_path(path, sizeof(path), remote);
    FILE *f = fopen(path, "r");
    char *line = malloc(2048);
    if (!s_btn || !line || !f) {
        free(line);
        if (f) {
            fclose(f);
        }
        return s_btn != NULL;            /* a new remote has no file yet */
    }
    while (s_nbtn < MAX_BUTTONS && fgets(line, 2048, f)) {
        line[strcspn(line, "\r\n")] = 0;
        char *name = strtok(line, "\t"), *kind = strtok(NULL, "\t"), *a = strtok(NULL, "\t"), *b = strtok(NULL, "\t");
        if (!name || !kind || !a || !b || name[0] == '#') {
            continue;
        }
        ir_button_t *x = &s_btn[s_nbtn];
        strlcpy(x->name, name, sizeof(x->name));
        if (strcmp(kind, "nec") == 0) {
            x->addr = (uint16_t)strtoul(a, NULL, 16);
            x->cmd = (uint8_t)strtoul(b, NULL, 16);
        } else if (strcmp(kind, "raw") == 0) {
            x->raw = true;
            x->carrier = strtoul(a, NULL, 10);
            x->t = malloc(MAX_RAW * sizeof(uint16_t));
            if (!x->t) {
                continue;
            }
            for (char *p = b; *p && x->n < MAX_RAW;) {
                x->t[x->n++] = (uint16_t)strtoul(p, &p, 10);
                while (*p == ',' || *p == ' ') {
                    p++;
                }
            }
        } else {
            continue;
        }
        s_nbtn++;
    }
    free(line);
    fclose(f);
    return true;
}

static bool save(const char *remote)
{
    mkdir("/sdcard/CardputerIDE", 0775);
    mkdir(REMOTE_DIR, 0775);
    char path[96];
    remote_path(path, sizeof(path), remote);
    FILE *f = fopen(path, "w");
    if (!f) {
        return false;
    }
    for (int i = 0; i < s_nbtn; i++) {
        const ir_button_t *x = &s_btn[i];
        if (!x->raw) {
            fprintf(f, "%s\tnec\t0x%04X\t0x%02X\n", x->name, x->addr, x->cmd);
            continue;
        }
        fprintf(f, "%s\traw\t%lu\t", x->name, (unsigned long)x->carrier);
        for (int k = 0; k < x->n; k++) {
            fprintf(f, k ? ",%u" : "%u", x->t[k]);
        }
        fputc('\n', f);
    }
    return fclose(f) == 0;
}

/* ---- IR ---- */

static bool near(uint16_t v, uint16_t want)
{
    return v > want * 7 / 10 && v < want * 13 / 10;
}

/* a NEC frame in raw timings -> address (8 or 16 bits) + command */
static bool nec_decode(const uint16_t *t, int n, uint16_t *addr, uint8_t *cmd)
{
    if (n < 66 || !near(t[0], 9000) || !near(t[1], 4500)) {
        return false;
    }
    uint32_t d = 0;
    for (int i = 0; i < 32; i++) {
        if (near(t[3 + i * 2], 1690)) {
            d |= 1u << i;
        } else if (!near(t[3 + i * 2], 560)) {
            return false;
        }
    }
    uint8_t a = d & 0xFF, na = (d >> 8) & 0xFF, c = (d >> 16) & 0xFF, nc = (d >> 24) & 0xFF;
    if ((uint8_t)~c != nc) {
        return false;
    }
    *addr = (uint8_t)~a == na ? a : (uint16_t)(d & 0xFFFF);
    *cmd = c;
    return true;
}

static bool send(const ir_button_t *x)
{
    return (x->raw ? pf_app_ir_send_raw(x->t, x->n, x->carrier) : pf_app_ir_send_nec(x->addr, x->cmd)) == ESP_OK;
}

/* Wait for a button on the receiver. true: *x filled (name empty) */
static bool learn_one(ir_button_t *x)
{
    int pin = rx_pin();
    esp_err_t err = pf_app_ir_rx_start(pin);
    if (err != ESP_OK) {
        char l2[PF_UI_COLS + 1];
        snprintf(l2, sizeof(l2), "on G%d (%s)", pin, esp_err_to_name(err));
        const char *l[] = {"Could not start the receiver", l2};
        message("Learn", l, 2, C_ERR);
        return false;
    }
    title("Learn a button");
    clear_body();
    char l1[PF_UI_COLS + 1];
    snprintf(l1, sizeof(l1), " receiver on G%d and press", pin);
    pf_ui_line(ROW_FIRST, C_FG, C_BG, " Point the remote at the IR");
    pf_ui_line(ROW_FIRST + 1, C_FG, C_BG, l1);
    pf_ui_line(ROW_FIRST + 2, C_FG, C_BG, " the button to learn");
    pf_ui_line(ROW_FIRST + 4, C_DIM, C_BG, " (needs an IR receiver module:");
    pf_ui_line(ROW_FIRST + 5, C_DIM, C_BG, "  OUT to the pin, VCC, GND)");
    hint(" Esc: cancel");
    pf_kbd_flush();
    uint16_t *t = malloc(256 * sizeof(uint16_t));
    bool got = false;
    while (t && !got) {
        pf_key_t k;
        if (pf_kbd_get(&k, 0) && (k.key == PF_KEY_ESC || k.key == PF_KEY_G0)) {
            break;
        }
        int n = pf_app_ir_rx_raw(t, 256, 100);
        if (n < 0) {
            break;
        }
        if (n < 6) {
            continue;                        /* nothing, noise, or a NEC repeat code */
        }
        memset(x, 0, sizeof(*x));
        if (nec_decode(t, n, &x->addr, &x->cmd)) {
            got = true;
        } else if (n <= MAX_RAW) {
            x->raw = true;
            x->carrier = 38000;              /* the receiver can't tell; 38 kHz suits most */
            x->n = n;
            x->t = malloc(n * sizeof(uint16_t));
            if (x->t) {
                memcpy(x->t, t, n * sizeof(uint16_t));
                got = true;
            }
        }
    }
    free(t);
    pf_app_ir_rx_stop();
    return got;
}

/* ---- screens ---- */

static int add_button(const char *remote, ir_button_t *x, const char *kind)
{
    if (s_nbtn >= MAX_BUTTONS) {
        const char *l[] = {"This remote is full"};
        message("Remote", l, 1, C_WARN);
        free(x->t);
        return -1;
    }
    char info[PF_UI_COLS + 1];
    if (x->raw) {
        snprintf(info, sizeof(info), "%s: raw, %u timings", kind, x->n);
    } else {
        snprintf(info, sizeof(info), "%s: NEC %04X %02X", kind, x->addr, x->cmd);
    }
    snprintf(x->name, sizeof(x->name), "Button %d", s_nbtn + 1);
    while (1) {
        if (!text_input("Button name", info, x->name, sizeof(x->name), false)) {
            free(x->t);
            return -1;
        }
        if (name_ok(x->name)) {
            break;
        }
        const char *l[] = {"Not a valid name", "", "No tabs or / \\ : * ? \" < > |"};
        message("Button name", l, 3, C_ERR);
    }
    s_btn[s_nbtn++] = *x;
    if (!save(remote)) {
        const char *l[] = {"Could not save the remote"};
        message("Remote", l, 1, C_ERR);
    }
    return s_nbtn - 1;
}

static bool add_nec_by_hand(ir_button_t *x)
{
    char a[8] = "00", c[8] = "00";
    if (!text_input("NEC code", "Address (hex, 00-FFFF)", a, sizeof(a), false) ||
        !text_input("NEC code", "Command (hex, 00-FF)", c, sizeof(c), false)) {
        return false;
    }
    char *ea, *ec;
    unsigned long av = strtoul(a, &ea, 16), cv = strtoul(c, &ec, 16);
    if (*ea || *ec || av > 0xFFFF || cv > 0xFF) {
        const char *l[] = {"Use hex numbers:", "address 00-FFFF, command 00-FF"};
        message("NEC code", l, 2, C_ERR);
        return false;
    }
    memset(x, 0, sizeof(*x));
    x->addr = (uint16_t)av;
    x->cmd = (uint8_t)cv;
    return true;
}

#define RET_TAB (-100)
static bool tab_key(const pf_key_t *k, int *sel, int *ret)
{
    if (k->key == PF_KEY_TAB) {
        *ret = RET_TAB;
        return true;
    }
    return false;
}

static void button_actions(const char *remote, int i)
{
    const char *items[] = {"Send", "Rename", "Delete"};
    int sel = 0;
    char ttl[PF_UI_COLS + 1];
    snprintf(ttl, sizeof(ttl), "%.20s", s_btn[i].name);
    int pick = list_menu(ttl, items, 3, &sel, " Enter: select  Esc: back", NULL);
    if (pick == 0) {
        send(&s_btn[i]);
    } else if (pick == 1) {
        char name[NAME_LEN];
        strlcpy(name, s_btn[i].name, sizeof(name));
        if (text_input("Rename", "New name", name, sizeof(name), false) && name_ok(name)) {
            strlcpy(s_btn[i].name, name, sizeof(s_btn[i].name));
            save(remote);
        }
    } else if (pick == 2) {
        char q[PF_UI_COLS + 1];
        snprintf(q, sizeof(q), "Delete %.18s?", s_btn[i].name);
        if (confirm("Delete", q, NULL)) {
            free(s_btn[i].t);
            memmove(&s_btn[i], &s_btn[i + 1], (s_nbtn - i - 1) * sizeof(ir_button_t));
            s_nbtn--;
            save(remote);
        }
    }
}

static void remote_open(const char *remote)
{
    if (!load(remote)) {
        const char *l[] = {"Not enough memory"};
        message("Remote", l, 1, C_ERR);
        return;
    }
    int sel = 0;
    char said[PF_UI_COLS + 1] = "";
    while (1) {
        int n = s_nbtn + 4;
        const char **items = malloc(n * sizeof(char *));
        if (!items) {
            break;
        }
        for (int i = 0; i < s_nbtn; i++) {
            items[i] = s_btn[i].name;
        }
        char info[PF_UI_COLS + 2];
        snprintf(info, sizeof(info), "\x02%s", said[0] ? said : s_nbtn ? "Enter sends  Tab: more" : "No buttons yet");
        items[s_nbtn] = info;
        items[s_nbtn + 1] = "+ Learn a button";
        items[s_nbtn + 2] = "+ Add a NEC code";
        items[s_nbtn + 3] = "\x02";
        char ttl[PF_UI_COLS + 1];
        snprintf(ttl, sizeof(ttl), "%.20s", remote);
        ui_list_key_hook(tab_key);
        int pick = list_menu(ttl, items, n - 1, &sel, " Enter: send  Tab: more  Esc: back", NULL);
        free(items);
        said[0] = 0;
        if (pick == RET_TAB) {
            if (sel < s_nbtn) {
                button_actions(remote, sel);
            }
            continue;
        }
        if (pick < 0) {
            break;
        }
        ir_button_t x;
        if (pick < s_nbtn) {
            snprintf(said, sizeof(said), send(&s_btn[pick]) ? "Sent: %.20s" : "Send failed: %.13s", s_btn[pick].name);
        } else if (pick == s_nbtn + 1) {
            if (learn_one(&x)) {
                int i = add_button(remote, &x, "Got");
                sel = i >= 0 ? i : sel;
            }
        } else if (pick == s_nbtn + 2) {
            if (add_nec_by_hand(&x)) {
                int i = add_button(remote, &x, "Code");
                sel = i >= 0 ? i : sel;
            }
        }
    }
    free_buttons();
}

static int list_remotes(char names[][NAME_LEN], int max)
{
    DIR *d = opendir(REMOTE_DIR);
    int n = 0;
    if (!d) {
        return 0;
    }
    struct dirent *e;
    while (n < max && (e = readdir(d))) {
        size_t len = strlen(e->d_name);
        if (e->d_name[0] == '.' || len < 5 || len - 4 >= NAME_LEN || strcasecmp(e->d_name + len - 4, ".txt") != 0) {
            continue;
        }
        memcpy(names[n], e->d_name, len - 4);
        names[n][len - 4] = 0;
        n++;
    }
    closedir(d);
    for (int i = 1; i < n; i++) {                /* sort by name */
        for (int j = i; j > 0 && strcasecmp(names[j - 1], names[j]) > 0; j--) {
            char tmp[NAME_LEN];
            memcpy(tmp, names[j], NAME_LEN);
            memcpy(names[j], names[j - 1], NAME_LEN);
            memcpy(names[j - 1], tmp, NAME_LEN);
        }
    }
    return n;
}

static void remote_actions(const char *name)
{
    const char *items[] = {"Open", "Rename", "Delete"};
    int sel = 0;
    char ttl[PF_UI_COLS + 1];
    snprintf(ttl, sizeof(ttl), "%.20s", name);
    int pick = list_menu(ttl, items, 3, &sel, " Enter: select  Esc: back", NULL);
    char from[96], to[96];
    remote_path(from, sizeof(from), name);
    if (pick == 0) {
        remote_open(name);
    } else if (pick == 1) {
        char nn[NAME_LEN];
        strlcpy(nn, name, sizeof(nn));
        if (text_input("Rename", "New name", nn, sizeof(nn), false) && name_ok(nn)) {
            remote_path(to, sizeof(to), nn);
            if (rename(from, to) != 0) {
                const char *l[] = {"Could not rename"};
                message("Rename", l, 1, C_ERR);
            }
        }
    } else if (pick == 2) {
        char q[PF_UI_COLS + 1];
        snprintf(q, sizeof(q), "Delete %.18s?", name);
        if (confirm("Delete", q, "With all its buttons.")) {
            unlink(from);
        }
    }
}

void remote_screen(void)
{
    if (!ui_ctx()->sd_ok) {
        const char *l[] = {"No SD card", "", "Remotes are kept on it"};
        message("Remote", l, 3, C_WARN);
        return;
    }
    char (*names)[NAME_LEN] = malloc(MAX_REMOTES * NAME_LEN);
    if (!names) {
        return;
    }
    int sel = 0;
    while (1) {
        int n = list_remotes(names, MAX_REMOTES);
        const char *items[MAX_REMOTES + 4];
        for (int i = 0; i < n; i++) {
            items[i] = names[i];
        }
        char pin[PF_UI_COLS + 1], v[8];
        snprintf(v, sizeof(v), "G%d", rx_pin());
        ui_row(pin, sizeof(pin), ROW_PICK, "Receiver pin", v);
        items[n] = n ? "\x02" : "\x02No remotes yet";
        items[n + 1] = "+ New remote";
        items[n + 2] = pin;
        ui_list_key_hook(tab_key);
        int pick = list_menu("Remote", items, n + 3, &sel, " Enter: open  Tab: more  Esc: back", NULL);
        if (pick == RET_TAB) {
            if (sel < n) {
                remote_actions(names[sel]);
            }
            continue;
        }
        if (pick < 0) {
            break;
        }
        if (pick < n) {
            remote_open(names[pick]);
        } else if (pick == n + 1) {
            char nn[NAME_LEN] = "";
            if (!text_input("New remote", "Name (e.g. TV)", nn, sizeof(nn), false)) {
                continue;
            }
            if (!name_ok(nn)) {
                const char *l[] = {"Not a valid name"};
                message("New remote", l, 1, C_ERR);
                continue;
            }
            free_buttons();
            s_btn = calloc(MAX_BUTTONS, sizeof(ir_button_t));
            if (s_btn && save(nn)) {
                free_buttons();
                remote_open(nn);
            } else {
                free_buttons();
                const char *l[] = {"Could not create it on", "the SD card"};
                message("New remote", l, 2, C_ERR);
            }
        } else if (pick == n + 2) {
            int i = 0;
            while (i < NPINS && PINS[i] != rx_pin()) {
                i++;
            }
            set_rx_pin(PINS[ui_wrap(i, ui_list_dir(), NPINS)]);
        }
    }
    free(names);
    pf_app_parts_reset();                        /* frees the IR channels */
}
