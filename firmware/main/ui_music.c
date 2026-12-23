/*
 * Music: plays MP3 and WAV files from CardputerIDE/music (or the folder of a file opened in
 * Files), one after another. Only while the player is open: Esc stops the music.
 *
 *   list     Enter: play from here     Esc: back
 *   player   Enter / Space: pause      < >: back / forward 10 s      ; .: previous / next
 *            r: repeat (off, all, one)  i: decoding stats  Esc: back to the list
 *   The one volume: Fn+[ / Fn+] (pf_volume), anywhere.
 *
 * A task on core 1 decodes (music_dec.c: minimp3, ~16.6 KB of stack) and writes to I2S; the
 * UI task (8 KB of stack: it must never decode) opens files, reading headers only, and reads
 * the task's position and level. Track changes stop the task first.
 */
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "driver/i2s_std.h"
#include "esp_heap_caps.h"
#include "esp_timer.h"
#include "pf_board.h"
#include "pf_font.h"
#include "music_dec.h"
#include "ui_priv.h"
#include "ui_tools.h"

#define MUSIC_DIR  "/sdcard/CardputerIDE/music"
#define MAX_TRACKS 256
#define CHUNK      256               /* frames a write */
#define HIST       220               /* level history columns */
#define TASK_STACK (24 * 1024)       /* minimp3 alone takes ~16.6 KB (mp3dec_decode_frame) */

/* screen */
#define NAME_Y   16
#define INFO_Y   42
#define GRAPH_X  10
#define GRAPH_Y  56
#define GRAPH_H  26
#define BAR_Y    88
#define TIME_Y   94

enum { REP_OFF, REP_ALL, REP_ONE };

typedef struct {
    char dir[160];
    char **name;                     /* file names, sorted */
    int n;
    /* playing */
    music_dec_t *dec;
    tools_audio_t au;
    int rate;                        /* the speaker is open at this rate (0 = closed) */
    TaskHandle_t task;
    volatile bool quit, done, paused;
    volatile int seek_ms;            /* -1: none */
    volatile uint32_t pos_ms;
    /* how it keeps up ('i' shows it): decoding time per audio time, the slowest read, dry runs */
    volatile int load_pct, worst_ms;
    volatile uint32_t underruns;
    uint8_t hist[HIST];              /* level history, 0..GRAPH_H/2, a ring */
    volatile int hist_head;
    int16_t buf[2 * CHUNK];
} music_t;

static music_t *s_mu;
#define M (*s_mu)

/* ---------- files ---------- */

static bool is_music(const char *name)
{
    const char *e = strrchr(name, '.');
    return name[0] != '.' && e && (!strcasecmp(e, ".mp3") || !strcasecmp(e, ".wav"));
}

static int cmp_name(const void *a, const void *b)
{
    return strcasecmp(*(char *const *)a, *(char *const *)b);
}

static void free_list(void)
{
    for (int i = 0; i < M.n; i++) {
        free(M.name[i]);
    }
    free(M.name);
    M.name = NULL;
    M.n = 0;
}

static void load_list(void)
{
    free_list();
    M.name = calloc(MAX_TRACKS, sizeof(char *));
    DIR *dp = opendir(M.dir);
    struct dirent *e;
    while (M.name && dp && (e = readdir(dp)) && M.n < MAX_TRACKS) {
        if (e->d_type != DT_DIR && is_music(e->d_name)) {
            M.name[M.n] = strdup(e->d_name);
            if (M.name[M.n]) {
                M.n++;
            }
        }
    }
    if (dp) {
        closedir(dp);
    }
    if (M.n) {
        qsort(M.name, (size_t)M.n, sizeof(char *), cmp_name);
    }
}

/* for the screen: ASCII only (one ? for each other character), at most n-1 bytes */
static void shown_name(char *out, size_t n, const char *s)
{
    size_t o = 0;
    for (; *s && o + 1 < n; s++) {
        unsigned char c = (unsigned char)*s;
        if (c >= 0x20 && c < 0x7F) {
            out[o++] = (char)c;
        } else if (c >= 0xC0 || c < 0x80) {
            out[o++] = '?';              /* the first byte of a UTF-8 character, or a control */
        }
    }
    out[o] = 0;
}

/* ---------- the audio task ---------- */

/* I2S ran out of samples (the DMA sent a buffer that wasn't refilled) */
static bool on_underrun(i2s_chan_handle_t h, i2s_event_data_t *e, void *ctx)
{
    if (s_mu) {
        s_mu->underruns++;
    }
    return false;
}

/* a peak (0..32767) as a height: -42..0 dBFS over 0..GRAPH_H/2, so quiet music shows too */
static uint8_t level_px(int peak)
{
    if (peak < 256) {
        return 0;
    }
    int db2 = 0;                                      /* half-dB steps below full scale */
    for (int p = peak; p < 32768; p += p / 16 + 1) {  /* ~0.5 dB a step */
        db2++;
    }
    int h = (84 - db2) * (GRAPH_H / 2) / 84;
    return (uint8_t)(h < 1 ? 1 : h);
}

static void audio_task(void *arg)
{
    int col_peak = 0, col_frames = 0;
    const int per_col = M.rate / 22;                  /* about 22 columns a second */
    int64_t busy = 0, worst = 0;
    int win = 0;                                      /* frames in this second */
    while (!M.quit) {
        int seek = M.seek_ms;
        if (seek >= 0) {
            M.seek_ms = -1;
            mdec_seek_ms(M.dec, (uint32_t)seek);
            M.pos_ms = mdec_pos_ms(M.dec);
        }
        size_t w;
        if (M.paused) {
            memset(M.buf, 0, sizeof(M.buf));
            i2s_channel_write(M.au.ch, M.buf, sizeof(M.buf), &w, 200);
            continue;
        }
        int64_t t0 = esp_timer_get_time();
        int n = mdec_read(M.dec, M.buf, CHUNK);
        int64_t dt = esp_timer_get_time() - t0;
        if (n <= 0) {
            break;
        }
        busy += dt;
        worst = dt > worst ? dt : worst;
        win += n;
        if (win >= M.rate) {                          /* each second of audio */
            M.load_pct = (int)(busy * M.rate / 10000 / win);
            M.worst_ms = (int)(worst / 1000);
            busy = worst = 0;
            win = 0;
        }
        for (int i = 0; i < 2 * n; i++) {
            int v = M.buf[i] < 0 ? -M.buf[i] : M.buf[i];
            col_peak = v > col_peak ? v : col_peak;
        }
        col_frames += n;
        if (col_frames >= per_col) {
            int h = M.hist_head;
            M.hist[h] = level_px(col_peak);
            M.hist_head = (h + 1) % HIST;
            col_peak = col_frames = 0;
        }
        i2s_channel_write(M.au.ch, M.buf, (size_t)n * 2 * sizeof(int16_t), &w, 1000);
        M.pos_ms = mdec_pos_ms(M.dec);
    }
    M.done = true;
    vTaskDelete(NULL);
}

static void stop_track(void)
{
    if (M.task) {
        M.quit = true;
        while (!M.done) {
            vTaskDelay(pdMS_TO_TICKS(5));
        }
        M.task = NULL;
    }
    mdec_close(M.dec);
    M.dec = NULL;
}

static void close_audio(void)
{
    if (M.rate) {
        tools_audio_close(&M.au);
        M.rate = 0;
    }
}

/* start track i; false with the reason in err */
static bool start_track(int i, char *err, size_t n)
{
    stop_track();
    char path[300];
    snprintf(path, sizeof(path), "%s/%s", M.dir, M.name[i]);
    if (heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL) < TASK_STACK + 4096) {
        snprintf(err, n, "Not enough memory");
        return false;
    }
    M.dec = mdec_open(path, err, n);
    if (!M.dec) {
        return false;
    }
    if (M.rate != mdec_rate(M.dec)) {
        close_audio();
        /* 12 x 480 frames: 130 ms at 44.1 kHz in DMA (23 KB), so a slow SD read or a long
         * frame doesn't run the speaker dry */
        if (!tools_audio_open_ex(&M.au, true, (uint32_t)mdec_rate(M.dec), NULL, 12, 480)) {
            snprintf(err, n, "The speaker did not start");
            mdec_close(M.dec);
            M.dec = NULL;
            return false;
        }
        M.rate = mdec_rate(M.dec);
        i2s_event_callbacks_t cb = {.on_send_q_ovf = on_underrun};
        i2s_channel_disable(M.au.ch);
        i2s_channel_register_event_callback(M.au.ch, &cb, NULL);
        i2s_channel_enable(M.au.ch);
    }
    memset(M.hist, 0, sizeof(M.hist));
    M.hist_head = 0;
    M.quit = M.done = false;
    M.seek_ms = -1;
    M.pos_ms = 0;
    M.load_pct = M.worst_ms = 0;
    M.underruns = 0;
    if (xTaskCreatePinnedToCore(audio_task, "music", TASK_STACK, NULL, 8, &M.task, 1) != pdPASS) {
        M.task = NULL;
        snprintf(err, n, "Not enough memory");
        mdec_close(M.dec);
        M.dec = NULL;
        return false;
    }
    return true;
}

/* ---------- player screen ---------- */

static void fmt_time(char *out, size_t n, uint32_t ms)
{
    uint32_t s = ms / 1000;
    if (s >= 3600) {
        snprintf(out, n, "%lu:%02lu:%02lu", (unsigned long)(s / 3600), (unsigned long)(s / 60 % 60),
                 (unsigned long)(s % 60));
    } else {
        snprintf(out, n, "%lu:%02lu", (unsigned long)(s / 60), (unsigned long)(s % 60));
    }
}

static void draw_track(int i)
{
    clear_body();
    char nm[96], l1[PF_UI_COLS + 1], l2[PF_UI_COLS + 1];
    shown_name(nm, sizeof(nm), M.name[i]);
    char *dot = strrchr(nm, '.');
    if (dot) {
        *dot = 0;                                     /* the extension is in the info line */
    }
    /* the name on one or two lines of 28 */
    size_t len = strlen(nm);
    if (len <= 28) {
        pf_ui_text_center(NAME_Y + 6, &pf_font_s, PF_WHITE, C_BG, nm);
    } else {
        size_t cut = 28;
        for (size_t k = 28; k > 14; k--) {
            if (nm[k] == ' ') {
                cut = k;
                break;
            }
        }
        snprintf(l1, sizeof(l1), "%.*s", (int)cut, nm);
        const char *rest = nm + cut + (nm[cut] == ' ');
        snprintf(l2, sizeof(l2), strlen(rest) > 28 ? "%.26s.." : "%s", rest);
        pf_ui_text_center(NAME_Y, &pf_font_s, PF_WHITE, C_BG, l1);
        pf_ui_text_center(NAME_Y + 12, &pf_font_s, PF_WHITE, C_BG, l2);
    }
}

static bool s_stats;                 /* 'i': how decoding keeps up, in place of the info line */

static void draw_stats(void)
{
    char s[48];
    snprintf(s, sizeof(s), "decode %d%%  slowest %d ms  dry %lu", M.load_pct, M.worst_ms,
             (unsigned long)M.underruns);
    pf_ui_text_center(INFO_Y, &pf_font_xs, M.underruns ? C_WARN : C_OK, C_BG, s);
}

static void draw_info(int i)
{
    char info[48];
    if (s_stats) {
        draw_stats();
        return;
    }
    if (M.dec) {
        int r = mdec_rate(M.dec);
        snprintf(info, sizeof(info), "%d/%d  %s  %d kbps  %d.%d kHz  %s", i + 1, M.n,
                 mdec_is_mp3(M.dec) ? "MP3" : "WAV", mdec_kbps(M.dec), r / 1000, r % 1000 / 100,
                 mdec_channels(M.dec) == 2 ? "stereo" : "mono");
    } else {
        snprintf(info, sizeof(info), "%d/%d", i + 1, M.n);
    }
    pf_ui_text_center(INFO_Y, &pf_font_xs, C_DIM, C_BG, info);
}

static void graph_cb(uint16_t *buf, int y0, int lines, void *ctx)
{
    const uint8_t *h = ctx;                           /* HIST heights, oldest first */
    const uint16_t bg = pf_ui_px(C_BG), on = pf_ui_px(PF_RGB(255, 120, 180)),
                   dim = pf_ui_px(PF_RGB(110, 60, 90)), mid = pf_ui_px(C_SEL_BG);
    for (int l = 0; l < lines; l++) {
        int y = y0 + l - GRAPH_Y - GRAPH_H / 2;       /* -GRAPH_H/2 .. +GRAPH_H/2 */
        uint16_t *row = buf + l * PF_UI_W;
        for (int x = 0; x < PF_UI_W; x++) {
            int c = x - GRAPH_X;
            uint16_t px = bg;
            if (c >= 0 && c < HIST) {
                int a = h[c];
                int ay = y < 0 ? -y : y;
                if (ay <= a && a > 0) {
                    px = c >= HIST - 3 ? on : (ay * 3 > a * 2 ? dim : on);
                } else if (y == 0 && c % 3 == 0) {
                    px = mid;
                }
            }
            row[x] = px;
        }
    }
}

static void draw_live(bool paused, int rep)
{
    /* level history */
    static uint8_t h[HIST];
    int head = M.hist_head;
    for (int i = 0; i < HIST; i++) {
        h[i] = M.hist[(head + i) % HIST];
    }
    pf_ui_render(GRAPH_Y, GRAPH_H + 1, graph_cb, h);
    if (s_stats) {
        draw_stats();
    }
    /* progress */
    uint32_t pos = M.pos_ms, len = M.dec ? mdec_len_ms(M.dec) : 0;
    if (pos > len) {
        len = pos;
    }
    int w = PF_UI_W - 2 * GRAPH_X;
    int fill = len ? (int)((uint64_t)pos * (uint64_t)w / len) : 0;
    pf_ui_fill(GRAPH_X, BAR_Y, fill, 3, PF_RGB(255, 120, 180));
    pf_ui_fill(GRAPH_X + fill, BAR_Y, w - fill, 3, PF_RGB(60, 64, 78));
    char a[12], b[12];
    fmt_time(a, sizeof(a), pos);
    fmt_time(b, sizeof(b), len);
    pf_ui_fill(0, TIME_Y, PF_UI_W, 12, C_BG);
    pf_ui_text_aa(GRAPH_X, TIME_Y, &pf_font_s, C_FG, C_BG, a);
    pf_ui_text_aa(PF_UI_W - GRAPH_X - (int)strlen(b) * pf_font_s.w, TIME_Y, &pf_font_s, C_DIM, C_BG, b);
    /* state */
    static const char *const REP[] = {"off", "all", "one"};
    char st[PF_UI_COLS + 1];
    snprintf(st, sizeof(st), " %-8s       r: repeat %s", paused ? "Paused" : "Playing", REP[rep]);
    pf_ui_line(ROW_STATUS, paused ? C_WARN : C_OK, C_BG, st);
}

/* play from track i until Esc */
static void player(int i)
{
    static int rep = REP_ALL;
    title("Music");
    hint(" Ent:pause <>:seek ;.:track");
    pf_power_hold(true);
    pf_kbd_flush();
    char err[48];
    bool playing = false, finished = false;
    int64_t err_until = 0;
    while (1) {
        if (!playing && !finished) {
            draw_track(i);
            playing = start_track(i, err, sizeof(err));
            M.paused = false;
            draw_info(i);
            if (!playing) {
                pf_ui_line(ROW_STATUS, C_ERR, C_BG, "");
                status(C_ERR, err);
                err_until = esp_timer_get_time() + 1500000;     /* then the next one */
            }
        }
        if (playing) {
            draw_live(M.paused, rep);
            if (M.done) {                             /* the end of the track */
                stop_track();
                playing = false;
                if (rep == REP_ONE) {
                    /* again */
                } else if (i + 1 < M.n || rep == REP_ALL) {
                    i = (i + 1) % M.n;
                } else {
                    finished = true;
                    pf_ui_line(ROW_STATUS, C_DIM, C_BG, " Finished: Enter plays again");
                }
                continue;
            }
        } else if (!finished && err_until && esp_timer_get_time() >= err_until) {
            err_until = 0;
            if (i + 1 < M.n) {
                i++;
            } else {
                finished = true;
                pf_ui_line(ROW_STATUS, C_DIM, C_BG, " Finished");
            }
            continue;
        }
        pf_key_t k;
        if (!pf_kbd_get_any(&k, pdMS_TO_TICKS(80))) {
            draw_sys_icons(false);
            continue;
        }
        if (k.key == PF_KEY_REDRAW) {
            title("Music");
            hint(" Ent:pause <>:seek ;.:track");
            draw_track(i);
            draw_info(i);
            continue;
        }
        if (k_back(&k)) {
            break;
        }
        int next = -1;
        if (k_enter(&k) || k.key == ' ') {
            if (finished) {
                finished = false;
                i = 0;
                continue;
            }
            if (playing) {
                M.paused = !M.paused;
            }
        } else if (k_left(&k) || k_right(&k)) {
            if (playing) {
                int to = (int)M.pos_ms + (k_right(&k) ? 10000 : -10000);
                M.seek_ms = to < 0 ? 0 : to;
            }
        } else if (k_up(&k)) {
            /* previous; or back to the start if 3 s in */
            next = playing && M.pos_ms > 3000 ? i : (i + M.n - 1) % M.n;
        } else if (k_down(&k)) {
            next = (i + 1) % M.n;
        } else if (k.key == 'r' || k.key == 'R') {
            rep = (rep + 1) % 3;
        } else if (k.key == 'i' || k.key == 'I') {
            s_stats = !s_stats;
            draw_info(i);
        }
        if (next >= 0) {
            stop_track();
            i = next;
            playing = finished = false;
            err_until = 0;
            status(C_DIM, "");
        }
    }
    stop_track();
    close_audio();
    pf_power_hold(false);
}

/* ---------- entry points ---------- */

static bool begin(const char *dir)
{
    if (!ui_ctx()->sd_ok) {
        const char *l[] = {"No SD card", "", "Music plays files from", "the SD card"};
        message("Music", l, 4, C_WARN);
        return false;
    }
    s_mu = calloc(1, sizeof(music_t));
    if (!s_mu) {
        const char *l[] = {"Not enough memory"};
        message("Music", l, 1, C_ERR);
        return false;
    }
    snprintf(M.dir, sizeof(M.dir), "%s", dir);
    load_list();
    return true;
}

static void end(void)
{
    free_list();
    free(s_mu);
    s_mu = NULL;
}

void music_screen(void)
{
    mkdir("/sdcard/CardputerIDE", 0775);
    mkdir(MUSIC_DIR, 0775);
    if (!begin(MUSIC_DIR)) {
        return;
    }
    if (!M.n) {
        const char *l[] = {"No music yet", "", "Put MP3 or WAV files in", "CardputerIDE/music", "",
                           "WebIDE: upload them there", "or use Files > USB drive"};
        message("Music", l, 7, C_INFO);
        end();
        return;
    }
    char **shown = calloc((size_t)M.n, sizeof(char *));
    for (int i = 0; shown && i < M.n; i++) {
        shown[i] = malloc(PF_UI_COLS);
        if (shown[i]) {
            shown_name(shown[i], PF_UI_COLS - 1, M.name[i]);
        }
    }
    int sel = 0;
    while (shown) {
        int pick = list_menu("Music", (const char *const *)shown, M.n, &sel, " Enter: play  Esc: back", NULL);
        if (pick < 0) {
            break;
        }
        player(pick);
    }
    for (int i = 0; shown && i < M.n; i++) {
        free(shown[i]);
    }
    free(shown);
    end();
}

void music_play_file(const char *path)
{
    char dir[160];
    snprintf(dir, sizeof(dir), "%s", path);
    char *slash = strrchr(dir, '/');
    if (!slash) {
        return;
    }
    *slash = 0;
    if (!begin(dir)) {
        return;
    }
    int at = 0;
    for (int i = 0; i < M.n; i++) {
        if (!strcmp(M.name[i], slash + 1)) {
            at = i;
        }
    }
    if (M.n) {
        player(at);
    }
    end();
}
