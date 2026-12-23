/*
 * Synth (Apps > Synth): design a sound with 16 knobs, play it on the keyboard like a
 * piano, record melodies. The engine is components/pf_synth.
 *
 * Play page            the keyboard is a piano, two rows = two octaves:
 *     Q 2 W 3 E R 5 T 6 Y 7 U I 9 O 0 P     upper octave (black keys on the number row)
 *     Z S X D C V G B H N J M , L . ; /     lower octave (black keys on the row above)
 *   - / =  octave down / up        [ / ]  volume
 *   Tab    next sound (Shift: back)        Enter  the knobs
 *   Space  record / stop (saved as a melody)    Backspace  melodies
 *   Esc    stop what plays; leave
 * Knobs page           Arrows pick a knob, - / = change it (Shift: in bigger steps),
 *                      the piano keys still play, Enter saves the sound, Esc back.
 * Files: CardputerIDE/synth/sounds/<name>.syn, CardputerIDE/synth/melodies/<name>.txt
 * (music text: see pf_synth.h; apps can play() them).
 */
#include <ctype.h>
#include <dirent.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "driver/i2s_std.h"
#include "esp_timer.h"
#include "nvs.h"
#include "pf_font.h"
#include "pf_synth.h"
#include "ui_priv.h"
#include "ui_tools.h"

#define SYN_DIR    "/sdcard/CardputerIDE/synth"
#define SOUND_DIR  SYN_DIR "/sounds"
#define MEL_DIR    SYN_DIR "/melodies"
#define MAX_SOUNDS 40
#define MAX_REC    2048
#define REC_BPM    120

#define SCOPE_Y    14
#define SCOPE_H    30
#define KEYS_Y     47
#define KEYS_H     52
#define WHITE_W    14
#define N_WHITE    17               /* C to E, two octaves and a bit */

/* ---------- state (allocated while Synth is open) ---------- */

typedef struct {
    pf_synth_t *syn;
    tools_audio_t au;
    volatile bool quit, done;
    int16_t scope[512];             /* the last two blocks */
    int vol;
} audio_t;

typedef struct {
    char names[MAX_SOUNDS][24];     /* saved sounds (file names without .syn) */
    int n_saved;
    int cur;                        /* index: presets first */
    pf_instr_t in;                  /* what plays (maybe changed with the knobs) */
    bool edited;
} sounds_t;

typedef struct {
    uint8_t row, col;
    int8_t note;
} held_t;

typedef struct {
    int octave;                     /* of the Z key */
    held_t held[16];
    int nheld;
    bool rec;
    int64_t rec_t0;
    pf_synth_rec_t *ev;
    int nev;
    char status[40];
    int64_t status_until;
} play_t;

/* all three only while Synth is open */
typedef struct {
    audio_t a;
    sounds_t s;
    play_t p;
} synth_ui_t;
static synth_ui_t *s_ui;
#define A (s_ui->a)
#define S (s_ui->s)
#define P (s_ui->p)

/* ---------- audio ---------- */


static void audio_task(void *arg)
{
    int16_t *mono = malloc(256 * sizeof(int16_t)), *st = malloc(512 * sizeof(int16_t));
    while (mono && st && !A.quit) {
        pf_synth_render(A.syn, mono, 256);
        for (int i = 0; i < 256; i++) {
            st[2 * i] = st[2 * i + 1] = mono[i];
        }
        memmove(A.scope, A.scope + 256, 256 * sizeof(int16_t));
        memcpy(A.scope + 256, mono, 256 * sizeof(int16_t));
        size_t w;
        i2s_channel_write(A.au.ch, st, 512 * sizeof(int16_t), &w, 200);
    }
    free(mono);
    free(st);
    A.done = true;
    vTaskDelete(NULL);
}

static bool audio_start(void)
{
    A.syn = pf_synth_new();
    if (!A.syn) {
        return false;
    }
    if (!tools_audio_open(&A.au, true, PF_SYNTH_RATE, "Synth")) {
        pf_synth_free(A.syn);
        return false;
    }
    tools_audio_volume(&A.au, A.vol);
    A.quit = A.done = false;
    if (xTaskCreatePinnedToCore(audio_task, "synth", 3072, NULL, 6, NULL, 1) != pdPASS) {
        tools_audio_close(&A.au);
        pf_synth_free(A.syn);
        return false;
    }
    return true;
}

static bool audio_stop(void)
{
    A.quit = true;
    for (int i = 0; i < 100 && !A.done; i++) {
        vTaskDelay(pdMS_TO_TICKS(5));
    }
    if (!A.done) {
        return false;                   /* still running: keep everything it uses */
    }
    tools_audio_close(&A.au);
    pf_synth_free(A.syn);
    A.syn = NULL;
    return true;
}

/* ---------- sounds: the presets, then the saved ones ---------- */


static int n_sounds(void)
{
    return PF_SYNTH_NPRESETS + S.n_saved;
}

static void scan_sounds(void)
{
    S.n_saved = 0;
    DIR *d = opendir(SOUND_DIR);
    struct dirent *e;
    while (d && (e = readdir(d)) && S.n_saved < MAX_SOUNDS) {
        size_t l = strlen(e->d_name);
        if (l > 4 && l < 28 && !strcmp(e->d_name + l - 4, ".syn")) {
            snprintf(S.names[S.n_saved++], sizeof(S.names[0]), "%.*s", (int)(l - 4), e->d_name);
        }
    }
    if (d) {
        closedir(d);
    }
}

static void load_sound(int i)
{
    S.cur = ui_wrap(i, 0, n_sounds());
    if (S.cur < PF_SYNTH_NPRESETS) {
        S.in = PF_SYNTH_PRESETS[S.cur];
    } else {
        char path[96];
        snprintf(path, sizeof(path), SOUND_DIR "/%s.syn", S.names[S.cur - PF_SYNTH_NPRESETS]);
        S.in = PF_SYNTH_PRESETS[0];
        snprintf(S.in.name, sizeof(S.in.name), "%s", S.names[S.cur - PF_SYNTH_NPRESETS]);
        pf_instr_load(&S.in, path);
    }
    S.edited = false;
    pf_synth_set_instr(A.syn, &S.in);
}

/* by name: a preset, or a saved sound */
static bool load_sound_named(const char *name)
{
    for (int i = 0; i < n_sounds(); i++) {
        const char *nm = i < PF_SYNTH_NPRESETS ? PF_SYNTH_PRESETS[i].name : S.names[i - PF_SYNTH_NPRESETS];
        if (!strcasecmp(nm, name)) {
            load_sound(i);
            return true;
        }
    }
    const pf_instr_t *p = pf_synth_preset(name);
    if (p) {
        load_sound((int)(p - PF_SYNTH_PRESETS));
        return true;
    }
    return false;
}

static void settings(bool save)
{
    nvs_handle_t h;
    if (nvs_open("cide", save ? NVS_READWRITE : NVS_READONLY, &h) != ESP_OK) {
        return;
    }
    uint8_t v = (uint8_t)A.vol;
    if (save) {
        nvs_set_u8(h, "synth_vol", v);
        nvs_commit(h);
    } else if (nvs_get_u8(h, "synth_vol", &v) == ESP_OK && v <= 100) {
        A.vol = v;
    }
    nvs_close(h);
}

/* ---------- the keyboard as a piano ---------- */

/* the key's character (no Shift) -> semitones from the base C; -1: not a note */
static int key_semi(int c)
{
    static const char LOW[] = "zsxdcvgbhnjm,l.;/";
    static const char HIGH[] = "q2w3er5t6y7ui9o0p";
    c = tolower(c);
    const char *p = strchr(LOW, c);
    if (c && p) {
        return (int)(p - LOW);
    }
    p = strchr(HIGH, c);
    return c && p ? 12 + (int)(p - HIGH) : -1;
}




static void rec_add(int note, bool on)
{
    if (P.rec && P.ev && P.nev < MAX_REC) {
        P.ev[P.nev++] = (pf_synth_rec_t){(uint32_t)((esp_timer_get_time() - P.rec_t0) / 1000), (uint8_t)note, on};
    }
}

static void all_up(void)
{
    for (int i = 0; i < P.nheld; i++) {
        pf_synth_note_off(A.syn, P.held[i].note);
        rec_add(P.held[i].note, false);
    }
    P.nheld = 0;
}

/* a note key went down or up; true if it was one */
static bool piano_key(const pf_key_t *k)
{
    if (k->mods & (PF_MOD_FN | PF_MOD_CTRL | PF_MOD_ALT | PF_MOD_OPT)) {
        return false;
    }
    if (!k->pressed) {
        for (int i = 0; i < P.nheld; i++) {
            if (P.held[i].row == k->row && P.held[i].col == k->col) {
                pf_synth_note_off(A.syn, P.held[i].note);
                rec_add(P.held[i].note, false);
                P.held[i] = P.held[--P.nheld];
                return true;
            }
        }
        return false;
    }
    int semi = key_semi(k->key);
    if (semi < 0) {
        return false;
    }
    int note = (P.octave + 1) * 12 + semi;
    if (note < 0 || note > 127 || P.nheld >= (int)(sizeof(P.held) / sizeof(P.held[0]))) {
        return true;
    }
    P.held[P.nheld++] = (held_t){k->row, k->col, (int8_t)note};
    pf_synth_note_on(A.syn, note, 0.9f);
    rec_add(note, true);
    return true;
}

/* ---------- drawing ---------- */

static void set_status(const char *s, int ms)
{
    snprintf(P.status, sizeof(P.status), "%s", s);
    P.status_until = esp_timer_get_time() + ms * 1000LL;
}

static void scope_cb(uint16_t *buf, int y0, int lines, void *ctx)
{
    const int16_t *sc = ctx;      /* already scaled to +-32767 = the band's height */
    uint16_t bg = pf_ui_px(C_BG), mid = pf_ui_px(C_SEL_BG), ln = pf_ui_px(C_OK);
    for (int l = 0; l < lines; l++) {
        int y = y0 + l - SCOPE_Y;
        uint16_t *row = buf + l * PF_UI_W;
        for (int x = 0; x < PF_UI_W; x++) {
            int a = SCOPE_H / 2 - sc[x] * (SCOPE_H / 2 - 1) / 32768;
            int b = x ? SCOPE_H / 2 - sc[x - 1] * (SCOPE_H / 2 - 1) / 32768 : a;
            int lo = a < b ? a : b, hi = a < b ? b : a;
            row[x] = y >= lo && y <= hi ? ln : y == SCOPE_H / 2 && x % 3 == 0 ? mid : bg;
        }
    }
}

static void draw_scope(void)
{
    static int16_t sc[PF_UI_W];
    /* start at a rising zero crossing, so the wave stands still */
    int start = 0;
    for (int i = 1; i < 256; i++) {
        if (A.scope[i - 1] < 0 && A.scope[i] >= 0) {
            start = i;
            break;
        }
    }
    /* fit the loudest part (quiet sounds are still visible; silence stays a line) */
    int peak = 3000;
    for (int i = 0; i < PF_UI_W; i++) {
        int v = abs(A.scope[i + start]);
        peak = v > peak ? v : peak;
    }
    for (int i = 0; i < PF_UI_W; i++) {
        int v = A.scope[i + start];
        sc[i] = (int16_t)(v * 30000 / peak);
    }
    pf_ui_render(SCOPE_Y, SCOPE_H, scope_cb, sc);
}

typedef struct {
    uint8_t on[16];                 /* notes lit */
    int base;                       /* MIDI note of the first white key */
} keys_ctx_t;

static bool lit(const keys_ctx_t *c, int note)
{
    return note >= 0 && note < 128 && (c->on[note / 8] >> (note % 8) & 1);
}

static void keys_cb(uint16_t *buf, int y0, int lines, void *ctx)
{
    const keys_ctx_t *c = ctx;
    static const int WHITE_SEMI[] = {0, 2, 4, 5, 7, 9, 11};
    uint16_t bg = pf_ui_px(C_BG), white = pf_ui_px(PF_RGB(226, 230, 238)), black = pf_ui_px(PF_RGB(28, 30, 40));
    uint16_t edge = pf_ui_px(PF_RGB(120, 126, 140)), hot = pf_ui_px(C_ACCENT);
    const int x0 = (PF_UI_W - N_WHITE * WHITE_W) / 2;
    for (int l = 0; l < lines; l++) {
        int y = y0 + l - KEYS_Y;
        uint16_t *row = buf + l * PF_UI_W;
        for (int x = 0; x < PF_UI_W; x++) {
            int dx = x - x0;
            if (dx < 0 || dx >= N_WHITE * WHITE_W) {
                row[x] = bg;
                continue;
            }
            int wi = dx / WHITE_W, wx = dx % WHITE_W;
            int wnote = c->base + (wi / 7) * 12 + WHITE_SEMI[wi % 7];
            uint16_t px = wx == 0 ? edge : lit(c, wnote) ? hot : white;
            if (y < KEYS_H * 6 / 10) {
                /* a black key straddles the line after C, D, F, G, A */
                int left = wi % 7, right_x = WHITE_W - wx;
                if (wx < 5 && left != 0 && left != 3) {        /* right half of the black key before */
                    int bn = wnote - 1;
                    px = lit(c, bn) ? hot : black;
                } else if (right_x <= 4 && left != 2 && left != 6 && wi < N_WHITE - 1) {
                    int bn = wnote + 1;
                    px = lit(c, bn) ? hot : black;
                }
            }
            row[x] = y == KEYS_H - 1 ? edge : px;
        }
    }
}

static void draw_keys(void)
{
    keys_ctx_t c = {.base = (P.octave + 1) * 12};
    pf_synth_notes(A.syn, c.on);
    for (int i = 0; i < P.nheld; i++) {
        c.on[P.held[i].note / 8] |= 1 << (P.held[i].note % 8);
    }
    pf_ui_render(KEYS_Y, KEYS_H, keys_cb, &c);
}

static void draw_title(void)
{
    char t[40];
    snprintf(t, sizeof(t), "Synth: %s%s", S.in.name, S.edited ? "*" : "");
    title(t);
}

static void draw_play_text(void)
{
    char l[PF_UI_COLS + 1];
    const int x0 = (PF_UI_W - N_WHITE * WHITE_W) / 2;
    pf_ui_fill(0, KEYS_Y + KEYS_H, PF_UI_W, 9, C_BG);
    for (int o = 0; o < 3; o++) {
        char nm[6];
        snprintf(nm, sizeof(nm), "C%d", P.octave + o);
        pf_ui_text_aa(x0 + o * 7 * WHITE_W + 2, KEYS_Y + KEYS_H, &pf_font_xs, C_DIM, C_BG, nm);
    }
    if (P.rec) {
        int s = (int)((esp_timer_get_time() - P.rec_t0) / 1000000);
        int ons = 0;
        for (int i = 0; i < P.nev; i++) {
            ons += P.ev[i].on;
        }
        snprintf(l, sizeof(l), "  REC %d:%02d  %d notes", s / 60, s % 60, ons);
        pf_ui_line(9, C_ERR, C_BG, l);
        pf_ui_fill(5, 9 * PF_UI_ROW_H + 3, 6, 6, C_ERR);
    } else if (esp_timer_get_time() < P.status_until) {
        snprintf(l, sizeof(l), " %s", P.status);
        pf_ui_line(9, C_ACCENT, C_BG, l);
    } else {
        snprintf(l, sizeof(l), " Vol %d%%  -/= octave  [/] vol", A.vol);
        pf_ui_line(9, C_DIM, C_BG, l);
    }
}

/* ---------- knobs ---------- */

#define KN_W 60
#define KN_H 26
static int s_knob;

static float knob_pos(const pf_synth_param_t *p, float v)
{
    if (p->step == 0) {                 /* times and frequencies: on a log scale */
        return logf(v / p->min) / logf(p->max / p->min);
    }
    return (v - p->min) / (p->max - p->min);
}

static void draw_knob(int i)
{
    const pf_synth_param_t *p = &PF_SYNTH_PARAMS[i];
    int x = (i % 4) * KN_W, y = 14 + (i / 4) * KN_H;
    bool sel = i == s_knob;
    uint16_t bg = sel ? C_SEL_BG : C_BG;
    pf_ui_fill(x, y, KN_W, KN_H, bg);
    pf_ui_text_aa(x + 3, y + 1, &pf_font_xs, sel ? C_ACCENT : C_DIM, bg, p->label);
    char v[16];
    pf_synth_param_text(p, &S.in, v, sizeof(v));
    v[7] = 0;
    pf_ui_text_aa(x + 3, y + 11, &pf_font_s, C_FG, bg, v);
    float pos = knob_pos(p, *pf_synth_param_ptr(p, &S.in));
    pos = pos < 0 ? 0 : pos > 1 ? 1 : pos;
    int w = KN_W - 8, f = (int)(w * pos + 0.5f);
    pf_ui_fill(x + 3, y + KN_H - 3, f, 2, sel ? C_ACCENT : C_INFO);
    pf_ui_fill(x + 3 + f, y + KN_H - 3, w - f, 2, sel ? C_BG : C_TILE);
}

static void knob_change(int dir, bool big)
{
    const pf_synth_param_t *p = &PF_SYNTH_PARAMS[s_knob];
    float *v = pf_synth_param_ptr(p, &S.in);
    float nv;
    if (p->names) {
        nv = *v + dir;
        if (nv > p->max) {
            nv = p->min;
        } else if (nv < p->min) {
            nv = p->max;
        }
    } else if (p->step == 0) {
        nv = *v * powf(2.0f, dir * (big ? 0.5f : 0.125f));
    } else {
        nv = *v + dir * p->step * (big ? 5 : 1);
    }
    pf_instr_set(&S.in, p->key, nv);
    S.edited = true;
    pf_synth_set_instr(A.syn, &S.in);
}

/* ---------- files ---------- */

static void safe_name(const char *in, char *out, size_t n)
{
    size_t o = 0;
    for (; *in && o + 1 < n; in++) {
        char c = *in;
        out[o++] = isalnum((unsigned char)c) || c == '-' || c == '_' ? c : c == ' ' ? '-' : '_';
    }
    out[o] = 0;
}

static void save_sound(void)
{
    char name[24];
    snprintf(name, sizeof(name), "%s", S.in.name);
    pf_kbd_app_mode(PF_KBD_APP_OFF);
    bool ok = text_input("Save sound", "Name:", name, sizeof(name), false) && name[0];
    pf_kbd_app_mode(PF_KBD_APP_KEYS);
    if (!ok) {
        return;
    }
    char fn[24], path[96];
    safe_name(name, fn, sizeof(fn));
    mkdir("/sdcard/CardputerIDE", 0775);
    mkdir(SYN_DIR, 0775);
    mkdir(SOUND_DIR, 0775);
    snprintf(path, sizeof(path), SOUND_DIR "/%s.syn", fn);
    snprintf(S.in.name, sizeof(S.in.name), "%s", fn);
    if (pf_instr_save(&S.in, path)) {
        scan_sounds();
        for (int i = 0; i < S.n_saved; i++) {
            if (!strcmp(S.names[i], fn)) {
                S.cur = PF_SYNTH_NPRESETS + i;
            }
        }
        S.edited = false;
        set_status("Sound saved", 2000);
    } else {
        set_status("Could not save the sound", 3000);
    }
}

static void rec_stop(void)
{
    all_up();
    P.rec = false;
    if (P.nev < 2) {
        set_status("Nothing recorded", 2000);
        return;
    }
    size_t cap = 64 + P.nev * 12;
    char *text = malloc(cap);
    int n = text ? pf_synth_notation(P.ev, P.nev, REC_BPM, text, cap) : -1;
    if (n < 0) {
        free(text);
        set_status("Out of memory", 3000);
        return;
    }
    mkdir("/sdcard/CardputerIDE", 0775);
    mkdir(SYN_DIR, 0775);
    mkdir(MEL_DIR, 0775);
    char path[96];
    struct stat st;
    int k = 1;
    for (; k < 10000; k++) {
        snprintf(path, sizeof(path), MEL_DIR "/melody-%04d.txt", k);
        if (stat(path, &st) != 0) {
            break;
        }
    }
    FILE *f = fopen(path, "w");
    bool ok = f && fprintf(f, "# CardputerIDE melody\n# sound: %s\n%s", S.in.name, text) > 0;
    if (f) {
        ok = fclose(f) == 0 && ok;
    }
    free(text);
    char msg[40];
    snprintf(msg, sizeof(msg), ok ? "Saved melody-%04d" : "Could not save", k);
    set_status(msg, 3000);
}

/* the melodies: Enter plays one, Fn+Backspace deletes it */
static int s_mel_sel;
static bool s_mel_del;

static bool mel_key(const pf_key_t *k, int *sel, int *ret)
{
    if (k->key == PF_KEY_DELETE) {
        s_mel_del = true;
        *ret = *sel;
        return true;
    }
    return false;
}

static void melodies(void)
{
    pf_kbd_app_mode(PF_KBD_APP_OFF);
    while (1) {
        char (*names)[32] = malloc(64 * 32);
        const char **items = malloc(64 * sizeof(char *));
        if (!names || !items) {
            free(names);
            free(items);
            break;
        }
        int n = 0;
        DIR *d = opendir(MEL_DIR);
        struct dirent *e;
        while (d && (e = readdir(d)) && n < 64) {
            size_t l = strlen(e->d_name);
            if (l > 4 && l < 32 && !strcmp(e->d_name + l - 4, ".txt")) {
                snprintf(names[n], sizeof(names[0]), "%.*s", (int)(l - 4), e->d_name);
                n++;
            }
        }
        if (d) {
            closedir(d);
        }
        qsort(names, n, 32, (int (*)(const void *, const void *))strcmp);
        for (int i = 0; i < n; i++) {
            items[i] = names[i];
        }
        if (!n) {
            const char *l[] = {"No melodies yet", "", "Space on the piano records", "one, or put music text in", "synth/melodies/*.txt"};
            message("Melodies", l, 5, C_DIM);
            free(names);
            free(items);
            break;
        }
        s_mel_del = false;
        ui_list_key_hook(mel_key);
        int r = list_menu("Melodies", items, n, &s_mel_sel, " Enter: play  Fn+Bksp: delete", NULL);
        char path[96], picked[32] = "";
        if (r >= 0) {
            snprintf(picked, sizeof(picked), "%s", names[r]);
        }
        free(names);
        free(items);
        if (r < 0) {
            break;
        }
        snprintf(path, sizeof(path), MEL_DIR "/%s.txt", picked);
        if (s_mel_del) {
            if (confirm("Melodies", "Delete this melody?", picked)) {
                unlink(path);
            }
            continue;
        }
        FILE *f = fopen(path, "r");
        char *text = f ? malloc(16384) : NULL;
        size_t len = text ? fread(text, 1, 16383, f) : 0;
        if (f) {
            fclose(f);
        }
        if (!text) {
            continue;
        }
        text[len] = 0;
        const char *snd = strstr(text, "# sound: ");
        if (snd) {
            char nm[24];
            sscanf(snd + 9, "%23[^\r\n]", nm);
            load_sound_named(nm);
        }
        char err[48];
        if (pf_synth_play(A.syn, text, err, sizeof(err))) {
            char msg[40];
            snprintf(msg, sizeof(msg), "Playing %.20s", picked);
            set_status(msg, 600000);
        } else {
            const char *l[] = {"Can't play it:", err};
            message("Melodies", l, 2, C_ERR);
        }
        free(text);
        break;
    }
    pf_kbd_app_mode(PF_KBD_APP_KEYS);
}

/* ---------- the screen ---------- */

enum { PG_PLAY, PG_KNOBS };

static void page_draw(int pg)
{
    draw_title();
    if (pg == PG_PLAY) {
        pf_ui_fill(0, PF_UI_ROW_H, PF_UI_W, KEYS_Y - PF_UI_ROW_H, C_BG);
        draw_keys();
        draw_play_text();
        hint(" Tab:sound Enter:knobs Spc:rec");
    } else {
        pf_ui_fill(0, PF_UI_ROW_H, PF_UI_W, PF_UI_H - PF_UI_ROW_H, C_BG);
        for (int i = 0; i < PF_SYNTH_NPARAMS; i++) {
            draw_knob(i);
        }
        hint(" Arrows -/= change Enter save");
    }
}

void synth_screen(void)
{
    s_ui = calloc(1, sizeof(synth_ui_t));
    if (!s_ui) {
        const char *l[] = {"Not enough memory"};
        message("Synth", l, 1, C_ERR);
        return;
    }
    P.octave = 3;
    A.vol = 75;
    settings(false);
    title("Synth");
    clear_body();
    if (!audio_start()) {
        free(s_ui);
        s_ui = NULL;
        return;
    }
    scan_sounds();
    load_sound(0);
    P.ev = malloc(sizeof(pf_synth_rec_t) * MAX_REC);
    int pg = PG_PLAY;
    page_draw(pg);
    pf_kbd_flush();
    pf_kbd_app_mode(PF_KBD_APP_KEYS);
    int64_t next_draw = 0;
    bool was_busy = false;
    while (1) {
        int64_t now = esp_timer_get_time();
        if (now >= next_draw) {
            next_draw = now + 50000;          /* 20 frames a second */
            if (pg == PG_PLAY) {
                draw_scope();
                draw_keys();
                draw_play_text();
            }
            bool busy = pf_synth_busy(A.syn);
            if (was_busy && !busy && esp_timer_get_time() < P.status_until && !strncmp(P.status, "Playing", 7)) {
                P.status_until = 0;               /* the melody ended */
            }
            was_busy = busy;
            draw_sys_icons(false);
        }
        pf_key_t k;
        /* Esc and G0 come on the UI queue, everything else (presses and releases) on the app's */
        if (pf_kbd_get_any(&k, 0)) {
            if (k.key == PF_KEY_REDRAW) {
                page_draw(pg);
                continue;
            }
            if (k.key == PF_KEY_ESC || k.key == PF_KEY_G0) {
                if (P.rec) {
                    rec_stop();
                } else if (pg == PG_KNOBS) {
                    pg = PG_PLAY;
                    page_draw(pg);
                } else if (pf_synth_busy(A.syn) && !P.nheld) {
                    pf_synth_stop(A.syn);
                    P.status_until = 0;
                } else {
                    break;
                }
            }
            continue;
        }
        if (!pf_kbd_app_get(&k, pdMS_TO_TICKS(10))) {
            continue;
        }
        if (piano_key(&k)) {
            continue;
        }
        if (!k.pressed) {
            continue;
        }
        bool shift = k.mods & PF_MOD_SHIFT;
        if (k.key == PF_KEY_TAB) {
            all_up();
            load_sound(S.cur + (shift ? -1 : 1));
            page_draw(pg);
        } else if (pg == PG_PLAY) {
            if (k.key == '-' || k.key == '_') {
                all_up();
                P.octave = P.octave > 0 ? P.octave - 1 : 0;
            } else if (k.key == '=' || k.key == '+') {
                all_up();
                P.octave = P.octave < 7 ? P.octave + 1 : 7;
            } else if (k.key == '[' || k.key == ']') {
                A.vol += k.key == ']' ? 5 : -5;
                A.vol = A.vol < 0 ? 0 : A.vol > 100 ? 100 : A.vol;
                tools_audio_volume(&A.au, A.vol);
                settings(true);
            } else if (k.key == ' ') {
                if (P.rec) {
                    rec_stop();
                } else if (P.ev) {
                    P.rec = true;
                    P.nev = 0;
                    P.rec_t0 = esp_timer_get_time();
                }
            } else if (k.key == PF_KEY_ENTER) {
                all_up();
                pg = PG_KNOBS;
                page_draw(pg);
            } else if (k.key == PF_KEY_BACKSPACE && !P.rec) {
                all_up();
                melodies();
                page_draw(pg);
            }
        } else {
            int old = s_knob;
            if (k.key == PF_KEY_LEFT) {
                s_knob = ui_wrap(s_knob, -1, PF_SYNTH_NPARAMS);
            } else if (k.key == PF_KEY_RIGHT) {
                s_knob = ui_wrap(s_knob, 1, PF_SYNTH_NPARAMS);
            } else if (k.key == PF_KEY_UP) {
                s_knob = ui_wrap(s_knob, -4, PF_SYNTH_NPARAMS);
            } else if (k.key == PF_KEY_DOWN) {
                s_knob = ui_wrap(s_knob, 4, PF_SYNTH_NPARAMS);
            } else if (k.key == '-' || k.key == '_' || k.key == '=' || k.key == '+') {
                knob_change(k.key == '=' || k.key == '+' ? 1 : -1, shift);
                draw_knob(s_knob);
                draw_title();
            } else if (k.key == PF_KEY_ENTER) {
                all_up();
                save_sound();
                page_draw(pg);
            }
            if (old != s_knob) {
                draw_knob(old);
                draw_knob(s_knob);
            }
        }
    }
    all_up();
    pf_kbd_app_mode(PF_KBD_APP_OFF);
    pf_kbd_flush();
    bool stopped = audio_stop();
    free(P.ev);
    P.ev = NULL;
    if (stopped) {                      /* the audio task is gone: nothing uses it any more */
        free(s_ui);
        s_ui = NULL;
    }
}
