/*
 * Messenger (Apps > Messenger): text chat and walkie-talkie voice with Cardputers nearby,
 * over ESP-NOW (Wi-Fi radio, no network or router needed, about 100 m in the open).
 *
 *   Menu   Open chat, your name, the room, the channel, who is nearby
 *   Chat   type and Enter sends; hold Tab to talk, let go to listen; Esc back
 *
 * Everyone in the same room on the same channel sees the messages. Connected to Wi-Fi, the
 * radio stays on that network's channel, so the others must use it too (shown on the screen).
 * Messages are broadcast and NOT encrypted: anyone nearby with this app can read and hear them.
 *
 * Packets: msg_proto.h. Text is sent three times (broadcasts have no acknowledgement) and
 * the copies are dropped by message id; voice is IMA ADPCM at 8 kHz, 50 ms a packet.
 */
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "driver/i2s_std.h"
#include "esp_mac.h"
#include "esp_now.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "nvs.h"
#include "pf_board.h"
#include "pf_font.h"
#include "pf_net.h"
#include "msg_proto.h"
#include "ui_priv.h"
#include "ui_tools.h"

#define HIST       48               /* chat lines kept */
#define PEERS      16
#define SEEN       32               /* recent message ids, to drop the repeats */
#define RING       8000             /* voice playback buffer: 1 s */
#define JITTER     1200             /* start playing with 150 ms in hand */
#define CHAT_Y     13
#define CHAT_ROWS  9
#define LINE_H     10
#define INPUT_Y    106
#define STATUS_Y   122

/* ---------- settings ---------- */

static struct {
    char name[MSG_NAME_MAX + 1];
    char room[17];
    uint8_t channel;
} C;

static void cfg_load(void)
{
    uint8_t mac[6] = {0};
    esp_read_mac(mac, ESP_MAC_WIFI_STA);
    snprintf(C.name, sizeof(C.name), "Cardputer%02X", mac[5]);
    snprintf(C.room, sizeof(C.room), "lobby");
    C.channel = 1;
    nvs_handle_t h;
    if (nvs_open("cide", NVS_READONLY, &h) == ESP_OK) {
        size_t n = sizeof(C.name);
        char tmp[20];
        if (nvs_get_str(h, "msg_name", tmp, &n) == ESP_OK && tmp[0]) {
            snprintf(C.name, sizeof(C.name), "%s", tmp);
        }
        n = sizeof(tmp);
        if (nvs_get_str(h, "msg_room", tmp, &n) == ESP_OK && tmp[0]) {
            snprintf(C.room, sizeof(C.room), "%s", tmp);
        }
        uint8_t ch;
        if (nvs_get_u8(h, "msg_ch", &ch) == ESP_OK && ch >= 1 && ch <= 13) {
            C.channel = ch;
        }
        nvs_close(h);
    }
}

static void cfg_save(void)
{
    nvs_handle_t h;
    if (nvs_open("cide", NVS_READWRITE, &h) == ESP_OK) {
        nvs_set_str(h, "msg_name", C.name);
        nvs_set_str(h, "msg_room", C.room);
        nvs_set_u8(h, "msg_ch", C.channel);
        nvs_commit(h);
        nvs_close(h);
    }
}

/* ---------- state ---------- */

typedef struct {
    uint8_t mac[6];
    int8_t rssi;
    uint8_t len;
    uint8_t data[MSG_MAX_PACKET];
} rx_t;

typedef struct {
    char who[MSG_NAME_MAX + 1];
    char text[MSG_TEXT_MAX + 1];
    uint8_t kind;               /* 0 someone, 1 me, 2 news */
} line_t;

typedef struct {
    uint8_t mac[6];
    char name[MSG_NAME_MAX + 1];
    int8_t rssi;
    int64_t last_us;
} peer_t;

typedef struct {
    QueueHandle_t rxq;
    int channel;
    line_t hist[HIST];
    int nhist;
    peer_t peers[PEERS];
    int npeers;
    struct {
        uint8_t mac[6];
        uint32_t id;
    } seen[SEEN];
    int seen_i;
    char input[MSG_TEXT_MAX + 1];
    int ninput;
    /* text being repeated */
    uint8_t resend[MSG_MAX_PACKET];
    size_t resend_len;
    int resends;
    int64_t resend_at;
    bool dirty_chat;
} msgr_t;

/* voice: the task owns the audio; the screen and the radio feed it */
typedef struct {
    volatile bool talk;             /* Tab held */
    volatile bool quit, done;
    volatile int level;             /* microphone, 0..100, for the screen */
    int16_t ring[RING];
    volatile uint32_t wr, rd;       /* samples written / played */
    volatile int64_t last_rx_us;    /* the last voice packet */
    uint8_t talker[6];
    char talker_name[MSG_NAME_MAX + 1];
    uint16_t next_seq;
    bool talker_on;
} voice_t;

/* both only while Messenger is open (about 28 KB) */
static msgr_t *s_m;
static voice_t *s_v;
#define M (*s_m)
#define V (*s_v)

static void news(const char *fmt, const char *who)
{
    line_t *l = &M.hist[M.nhist % HIST];
    M.nhist++;
    l->kind = 2;
    l->who[0] = 0;
    snprintf(l->text, sizeof(l->text), fmt, who);
    M.dirty_chat = true;
}

static void add_line(const char *who, const char *text, size_t n, int kind)
{
    line_t *l = &M.hist[M.nhist % HIST];
    M.nhist++;
    l->kind = (uint8_t)kind;
    snprintf(l->who, sizeof(l->who), "%s", who);
    size_t o = 0;
    for (size_t i = 0; i < n && o < MSG_TEXT_MAX; i++) {
        char c = text[i];
        l->text[o++] = c >= 0x20 && c < 0x7F ? c : '?';
    }
    l->text[o] = 0;
    M.dirty_chat = true;
}

/* ---------- radio ---------- */

static const uint8_t BCAST[6] = {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF};

static void on_recv(const esp_now_recv_info_t *info, const uint8_t *data, int len)
{
    if (!s_m || !M.rxq || len <= 0 || len > (int)MSG_MAX_PACKET) {
        return;
    }
    rx_t r;
    memcpy(r.mac, info->src_addr, 6);
    r.rssi = info->rx_ctrl ? (int8_t)info->rx_ctrl->rssi : 0;
    r.len = (uint8_t)len;
    memcpy(r.data, data, len);
    xQueueSend(M.rxq, &r, 0);       /* full: dropped */
}

static void send_packet(int type, uint32_t id, uint16_t seq, const void *payload, size_t len)
{
    uint8_t pkt[MSG_MAX_PACKET];
    size_t n = msg_build(pkt, type, C.room, C.name, id, seq, payload, len);
    esp_now_send(BCAST, pkt, n);
}

static bool radio_start(void)
{
    M.channel = pf_net_radio_hold(true, C.channel);
    if (M.channel < 0) {
        return false;
    }
    M.rxq = xQueueCreate(24, sizeof(rx_t));
    if (!M.rxq || esp_now_init() != ESP_OK) {
        if (M.rxq) {
            vQueueDelete(M.rxq);
            M.rxq = NULL;
        }
        pf_net_radio_hold(false, 0);
        return false;
    }
    esp_now_peer_info_t p = {.channel = 0, .ifidx = WIFI_IF_STA, .encrypt = false};
    memcpy(p.peer_addr, BCAST, 6);
    esp_now_add_peer(&p);
    esp_now_register_recv_cb(on_recv);
    return true;
}

static void radio_stop(void)
{
    esp_now_unregister_recv_cb();
    esp_now_deinit();
    pf_net_radio_hold(false, 0);
    vTaskDelay(pdMS_TO_TICKS(20));
    if (M.rxq) {
        vQueueDelete(M.rxq);
        M.rxq = NULL;
    }
}

static bool seen_before(const uint8_t *mac, uint32_t id)
{
    for (int i = 0; i < SEEN; i++) {
        if (M.seen[i].id == id && !memcmp(M.seen[i].mac, mac, 6)) {
            return true;
        }
    }
    memcpy(M.seen[M.seen_i].mac, mac, 6);
    M.seen[M.seen_i].id = id;
    M.seen_i = (M.seen_i + 1) % SEEN;
    return false;
}

static peer_t *peer_of(const uint8_t *mac, const msg_head_t *h, int8_t rssi)
{
    for (int i = 0; i < M.npeers; i++) {
        if (!memcmp(M.peers[i].mac, mac, 6)) {
            peer_t *p = &M.peers[i];
            snprintf(p->name, sizeof(p->name), "%.*s", MSG_NAME_MAX, h->name);
            p->rssi = rssi;
            p->last_us = esp_timer_get_time();
            return p;
        }
    }
    if (M.npeers == PEERS) {
        return NULL;
    }
    peer_t *p = &M.peers[M.npeers++];
    memcpy(p->mac, mac, 6);
    snprintf(p->name, sizeof(p->name), "%.*s", MSG_NAME_MAX, h->name);
    p->rssi = rssi;
    p->last_us = esp_timer_get_time();
    news("%s is here", p->name);
    return p;
}

static void voice_in(const uint8_t *mac, const msg_head_t *h, const uint8_t *pl)
{
    int64_t now = esp_timer_get_time();
    if (V.talk) {
        return;                         /* half duplex: we are talking */
    }
    if (V.talker_on && memcmp(V.talker, mac, 6) && now - V.last_rx_us < 600000) {
        return;                         /* someone else has the air */
    }
    if (!V.talker_on || memcmp(V.talker, mac, 6)) {
        memcpy(V.talker, mac, 6);
        snprintf(V.talker_name, sizeof(V.talker_name), "%.*s", MSG_NAME_MAX, h->name);
        V.next_seq = h->seq;
        V.talker_on = true;
    }
    int16_t gap = (int16_t)(h->seq - V.next_seq);
    if (gap < 0) {
        return;                         /* late or repeated */
    }
    msg_voice_t v;
    memcpy(&v, pl, sizeof(v));
    int16_t pcm[MSG_VOICE_N];
    adpcm_state_t st = {v.pred, (int8_t)(v.index > 88 ? 88 : v.index)};
    adpcm_decode(&st, v.data, MSG_VOICE_N, pcm);
    uint32_t wr = V.wr;
    if (gap > 0 && gap <= 2) {          /* lost packets: silence in their place */
        for (int i = 0; i < gap * MSG_VOICE_N; i++) {
            V.ring[wr++ % RING] = 0;
        }
    }
    if (wr - V.rd + MSG_VOICE_N > RING) {
        V.rd = wr - (RING - MSG_VOICE_N);   /* too far behind: drop the oldest */
    }
    for (int i = 0; i < MSG_VOICE_N; i++) {
        V.ring[wr++ % RING] = pcm[i];
    }
    __atomic_store_n(&V.wr, wr, __ATOMIC_RELEASE);
    V.next_seq = h->seq + 1;
    V.last_rx_us = now;
}

static void handle(const rx_t *r)
{
    msg_head_t h;
    const uint8_t *pl;
    size_t pn;
    if (!msg_parse(r->data, r->len, &h, &pl, &pn) || h.room != msg_room_hash(C.room)) {
        return;
    }
    peer_of(r->mac, &h, r->rssi);
    switch (h.type) {
    case MSG_TEXT:
        if (!seen_before(r->mac, h.id)) {
            char who[MSG_NAME_MAX + 1];
            snprintf(who, sizeof(who), "%.*s", MSG_NAME_MAX, h.name);
            add_line(who, (const char *)pl, pn, 0);
            pf_power_wake();
        }
        break;
    case MSG_VOICE:
        voice_in(r->mac, &h, pl);
        break;
    case MSG_VOICE_END:
        if (V.talker_on && !memcmp(V.talker, r->mac, 6)) {
            V.last_rx_us = 0;           /* the air is free */
        }
        break;
    }
}

/* ---------- voice task ---------- */

static void voice_task(void *arg)
{
    tools_audio_t au = {0};
    int mode = 0;                       /* 0 nothing open, 1 microphone, 2 speaker */
    int16_t *st = malloc(2 * MSG_VOICE_N * sizeof(int16_t));
    if (!st) {
        V.done = true;
        vTaskDelete(NULL);
        return;
    }
    adpcm_state_t enc = {0};
    uint32_t id = esp_random();
    uint16_t seq = 0;
    float peak_s = 2000;
    int64_t idle_since = 0;
    while (!V.quit) {
        int want = V.talk ? 1 : (V.wr != V.rd ? 2 : (mode == 2 && esp_timer_get_time() - idle_since < 800000 ? 2 : 0));
        if (want != mode) {
            if (mode) {
                tools_audio_close(&au);
            }
            mode = 0;
            if (want && tools_audio_open(&au, want == 2, MSG_RATE, NULL)) {
                mode = want;
                if (mode == 2) {
                    tools_audio_volume(&au, 80);
                    idle_since = esp_timer_get_time();
                } else {
                    enc = (adpcm_state_t){0};
                    seq = 0;
                    id = esp_random();
                }
            } else if (want) {
                vTaskDelay(pdMS_TO_TICKS(100));     /* the codec is busy: try again */
                continue;
            }
        }
        if (mode == 1) {
            size_t got = 0;
            i2s_channel_read(au.ch, st, 2 * MSG_VOICE_N * sizeof(int16_t), &got, 200);
            int16_t pcm[MSG_VOICE_N];
            int peak = 1;
            for (int i = 0; i < MSG_VOICE_N; i++) {
                pcm[i] = st[2 * i];
                int a = abs(pcm[i]);
                peak = a > peak ? a : peak;
            }
            /* automatic gain: aim the speech peaks at about a third of full scale */
            peak_s = peak > peak_s ? peak : peak_s * 0.95f + 1;
            float gain = 11000.0f / peak_s;
            gain = gain < 1 ? 1 : gain > 12 ? 12 : gain;
            for (int i = 0; i < MSG_VOICE_N; i++) {
                int v = (int)(pcm[i] * gain);
                pcm[i] = (int16_t)(v > 32767 ? 32767 : v < -32768 ? -32768 : v);
            }
            V.level = peak * 100 / 32768 * (int)gain;
            msg_voice_t v = {.pred = enc.pred, .index = (uint8_t)enc.index};
            adpcm_encode(&enc, pcm, MSG_VOICE_N, v.data);
            send_packet(MSG_VOICE, id, seq++, &v, sizeof(v));
            if (!V.talk) {
                send_packet(MSG_VOICE_END, id, seq, NULL, 0);
            }
        } else if (mode == 2) {
            uint32_t have = __atomic_load_n(&V.wr, __ATOMIC_ACQUIRE) - V.rd;
            bool ended = esp_timer_get_time() - V.last_rx_us > 300000;
            if (have >= JITTER || (have > 0 && ended)) {
                int n = have > MSG_VOICE_N ? MSG_VOICE_N : (int)have;
                for (int i = 0; i < n; i++) {
                    st[2 * i] = st[2 * i + 1] = V.ring[(V.rd + i) % RING];
                }
                V.rd += n;
                size_t w;
                i2s_channel_write(au.ch, st, n * 4, &w, 200);
                idle_since = esp_timer_get_time();
            } else {
                vTaskDelay(pdMS_TO_TICKS(10));
            }
        } else {
            V.level = 0;
            vTaskDelay(pdMS_TO_TICKS(20));
        }
    }
    if (mode == 1) {
        send_packet(MSG_VOICE_END, id, seq, NULL, 0);
    }
    if (mode) {
        tools_audio_close(&au);
    }
    free(st);
    V.done = true;
    vTaskDelete(NULL);
}

/* ---------- drawing ---------- */

static void draw_chat(void)
{
    /* wrap the last lines to 40 columns, newest at the bottom */
    char rows[CHAT_ROWS][41];
    uint8_t kinds[CHAT_ROWS];
    int prefix[CHAT_ROWS];
    int r = CHAT_ROWS;
    for (int i = M.nhist - 1; i >= 0 && i >= M.nhist - HIST && r > 0; i--) {
        const line_t *l = &M.hist[i % HIST];
        char full[MSG_NAME_MAX + MSG_TEXT_MAX + 4];
        int pl = l->kind == 2 ? 0 : snprintf(full, sizeof(full), "%s: ", l->kind == 1 ? "me" : l->who);
        snprintf(full + pl, sizeof(full) - pl, "%s", l->text);
        int n = strlen(full), parts = (n + 39) / 40;
        parts = parts ? parts : 1;
        for (int p = parts - 1; p >= 0 && r > 0; p--) {
            r--;
            snprintf(rows[r], sizeof(rows[r]), "%.40s", full + p * 40);
            kinds[r] = l->kind;
            prefix[r] = p == 0 ? pl : 0;
        }
    }
    for (int i = 0; i < CHAT_ROWS; i++) {
        int y = CHAT_Y + i * LINE_H;
        pf_ui_fill(0, y, PF_UI_W, LINE_H, C_BG);
        if (i < r) {
            continue;
        }
        uint16_t who_c = kinds[i] == 1 ? C_ACCENT : C_INFO, text_c = kinds[i] == 2 ? C_DIM : C_FG;
        if (prefix[i]) {
            char who[20];
            snprintf(who, sizeof(who), "%.*s", prefix[i], rows[i]);
            pf_ui_text_aa(0, y, &pf_font_xs, who_c, C_BG, who);
        }
        pf_ui_text_aa(prefix[i] * pf_font_xs.w, y, &pf_font_xs, text_c, C_BG, rows[i] + prefix[i]);
    }
    M.dirty_chat = false;
}

static void draw_input(bool talking)
{
    pf_ui_fill(0, INPUT_Y - 2, PF_UI_W, 1, C_SEL_BG);
    pf_ui_fill(0, INPUT_Y, PF_UI_W, 14, talking ? C_BG : C_FIELD);
    if (talking) {
        pf_ui_fill(4, INPUT_Y + 3, 7, 7, C_ERR);
        pf_ui_text_aa(16, INPUT_Y + 1, &pf_font_s, C_ERR, C_BG, "TALKING");
        int w = V.level * 160 / 100;
        w = w > 160 ? 160 : w;
        pf_ui_fill(76, INPUT_Y + 4, w, 6, C_OK);
        pf_ui_fill(76 + w, INPUT_Y + 4, 160 - w, 6, C_TILE);
        return;
    }
    char shown[PF_UI_COLS + 1];
    const char *t = M.ninput > PF_UI_COLS - 3 ? M.input + M.ninput - (PF_UI_COLS - 3) : M.input;
    snprintf(shown, sizeof(shown), "> %s_", t);
    pf_ui_text_aa(0, INPUT_Y + 1, &pf_font_s, M.ninput ? C_FG : C_DIM, C_FIELD, shown);
}

static int peers_here(void)
{
    int n = 0;
    int64_t now = esp_timer_get_time();
    for (int i = 0; i < M.npeers; i++) {
        n += now - M.peers[i].last_us < 15000000;
    }
    return n;
}

static void draw_status(void)
{
    char l[48];
    uint16_t c = C_DIM;
    if (V.talker_on && esp_timer_get_time() - V.last_rx_us < 600000) {
        snprintf(l, sizeof(l), " %s is talking", V.talker_name);
        c = C_ACCENT;
    } else {
        snprintf(l, sizeof(l), " ch %d  %d here   Enter send  Tab talk", M.channel, peers_here());
    }
    pf_ui_fill(0, STATUS_Y, PF_UI_W, PF_UI_H - STATUS_Y, C_BG);
    pf_ui_text_aa(0, STATUS_Y, &pf_font_xs, c, C_BG, l);
}

/* ---------- screens ---------- */

static void chat(void)
{
    char ttl[32];
    snprintf(ttl, sizeof(ttl), "Chat: %s", C.room);
    title(ttl);
    pf_ui_fill(0, PF_UI_ROW_H, PF_UI_W, PF_UI_H - PF_UI_ROW_H, C_BG);
    M.dirty_chat = true;
    draw_input(false);
    draw_status();
    pf_kbd_flush();
    pf_kbd_app_mode(PF_KBD_APP_KEYS);
    int64_t next_hello = 0, next_status = 0;
    bool was_talking = false;
    while (1) {
        int64_t now = esp_timer_get_time();
        rx_t r;
        while (xQueueReceive(M.rxq, &r, 0) == pdTRUE) {
            handle(&r);
        }
        if (now >= next_hello) {
            send_packet(MSG_HELLO, esp_random(), 0, NULL, 0);
            next_hello = now + 4000000 + (esp_random() % 1000000);
        }
        if (M.resends > 0 && now >= M.resend_at) {
            esp_now_send(BCAST, M.resend, M.resend_len);
            M.resends--;
            M.resend_at = now + 40000;
        }
        if (V.talker_on && now - V.last_rx_us > 1500000) {
            V.talker_on = false;
        }
        for (int i = 0; i < M.npeers; i++) {
            if (M.peers[i].last_us && now - M.peers[i].last_us > 15000000) {
                news("%s left", M.peers[i].name);
                M.peers[i] = M.peers[--M.npeers];
                i--;
            }
        }
        if (M.dirty_chat) {
            draw_chat();
        }
        if (V.talk || was_talking) {
            draw_input(V.talk);
            was_talking = V.talk;
        }
        if (now >= next_status) {
            draw_status();
            draw_sys_icons(false);
            next_status = now + 300000;
        }
        pf_key_t k;
        if (pf_kbd_get_any(&k, 0)) {
            if (k.key == PF_KEY_REDRAW) {
                title(ttl);
                pf_ui_fill(0, PF_UI_ROW_H, PF_UI_W, PF_UI_H - PF_UI_ROW_H, C_BG);
                M.dirty_chat = true;
                draw_input(V.talk);
                draw_status();
            } else if (k.key == PF_KEY_ESC || k.key == PF_KEY_G0) {
                break;
            }
            continue;
        }
        if (!pf_kbd_app_get(&k, pdMS_TO_TICKS(15))) {
            continue;
        }
        if (k.key == PF_KEY_TAB) {
            V.talk = k.pressed;         /* hold to talk */
            if (!k.pressed) {
                draw_input(false);
            }
            continue;
        }
        if (!k.pressed || V.talk) {
            continue;
        }
        if (k.key == PF_KEY_ENTER && M.ninput) {
            uint32_t id = esp_random();
            M.resend_len = msg_build(M.resend, MSG_TEXT, C.room, C.name, id, 0, M.input, M.ninput);
            esp_now_send(BCAST, M.resend, M.resend_len);
            M.resends = 2;
            M.resend_at = now + 40000;
            add_line(C.name, M.input, M.ninput, 1);
            M.ninput = 0;
            M.input[0] = 0;
        } else if (k.key == PF_KEY_BACKSPACE && M.ninput) {
            M.input[--M.ninput] = 0;
        } else if (k.key >= 0x20 && k.key < 0x7F && M.ninput < MSG_TEXT_MAX) {
            M.input[M.ninput++] = (char)k.key;
            M.input[M.ninput] = 0;
        } else {
            continue;
        }
        draw_input(false);
    }
    V.talk = false;
    pf_kbd_app_mode(PF_KBD_APP_OFF);
    pf_kbd_flush();
}

static void people(void)
{
    static char rows[PEERS + 1][PF_UI_COLS + 1];
    const char *items[PEERS + 1];
    int n = 0;
    int64_t now = esp_timer_get_time();
    for (int i = 0; i < M.npeers; i++) {
        rx_t r;
        while (xQueueReceive(M.rxq, &r, 0) == pdTRUE) {
            handle(&r);
        }
        snprintf(rows[n], sizeof(rows[n]), "%-12s %4d dBm %3ds", M.peers[i].name, M.peers[i].rssi,
                 (int)((now - M.peers[i].last_us) / 1000000));
        items[n] = rows[n];
        n++;
    }
    if (!n) {
        const char *l[] = {"Nobody seen yet", "", "Others need Messenger open", "in the same room, on the", "same channel"};
        message("People nearby", l, 5, C_DIM);
        return;
    }
    int sel = 0;
    list_menu("People nearby", items, n, &sel, " Esc: back", NULL);
}

void messenger_screen(void)
{
    cfg_load();
    s_m = calloc(1, sizeof(msgr_t));
    s_v = calloc(1, sizeof(voice_t));
    if (!s_m || !s_v) {
        free(s_m);
        free(s_v);
        s_m = NULL;
        s_v = NULL;
        const char *l[] = {"Not enough memory"};
        message("Messenger", l, 1, C_ERR);
        return;
    }
    title("Messenger");
    clear_body();
    status(C_WARN, "Starting the radio...");
    if (!radio_start()) {
        const char *l[] = {"The radio did not start", "", "Try again in a moment"};
        message("Messenger", l, 3, C_ERR);
        goto out;
    }
    if (xTaskCreatePinnedToCore(voice_task, "voice", 4096, NULL, 6, NULL, 1) != pdPASS) {
        radio_stop();
        goto out;
    }
    pf_power_hold(true);                /* messages arrive with the screen off too */
    news("Room %s: hold Tab to talk", C.room);
    int sel = 0;
    while (1) {
        char r_name[PF_UI_COLS + 1], r_room[PF_UI_COLS + 1], r_ch[PF_UI_COLS + 1], r_people[PF_UI_COLS + 1], v[16];
        ui_row(r_name, sizeof(r_name), ROW_GO, "Your name", C.name);
        ui_row(r_room, sizeof(r_room), ROW_GO, "Room", C.room);
        snprintf(v, sizeof(v), "%d", M.channel);
        ui_row(r_ch, sizeof(r_ch), ROW_PICK, "Channel", v);
        snprintf(v, sizeof(v), "%d", peers_here());
        ui_row(r_people, sizeof(r_people), ROW_GO, "People nearby", v);
        const char *items[] = {"Open chat", r_name, r_room, r_ch, r_people, "\x02Not encrypted: anyone near", "\x02with Messenger can read it"};
        int r = list_menu("Messenger", items, 7, &sel, " Enter: open   Esc: leave", NULL);
        if (r < 0) {
            break;
        }
        switch (r) {
        case 0:
            chat();
            break;
        case 1: {
            char n[MSG_NAME_MAX + 1];
            snprintf(n, sizeof(n), "%s", C.name);
            if (text_input("Your name", "Up to 12 letters:", n, sizeof(n), false) && n[0]) {
                snprintf(C.name, sizeof(C.name), "%s", n);
                cfg_save();
            }
            break;
        }
        case 2: {
            char n[17];
            snprintf(n, sizeof(n), "%s", C.room);
            if (text_input("Room", "Same room = same chat:", n, sizeof(n), false) && n[0]) {
                snprintf(C.room, sizeof(C.room), "%s", n);
                M.npeers = 0;
                cfg_save();
            }
            break;
        }
        case 3: {
            pf_net_status_t ns;
            pf_net_get_status(&ns);
            if (ns.state == PF_NET_CONNECTED) {
                const char *l[] = {"On Wi-Fi the radio stays", "on the network's channel", "", "The others must use it too"};
                message("Channel", l, 4, C_DIM);
                break;
            }
            C.channel = (uint8_t)ui_wrap(C.channel - 1, ui_list_dir(), 13) + 1;
            M.channel = pf_net_radio_hold(true, C.channel);   /* held already: this moves it */
            M.npeers = 0;
            cfg_save();
            break;
        }
        case 4:
            people();
            break;
        }
    }
    pf_power_hold(false);
    V.quit = true;
    for (int i = 0; i < 100 && !V.done; i++) {
        vTaskDelay(pdMS_TO_TICKS(10));
    }
    radio_stop();
out:
    if (V.done || !V.quit) {            /* the voice task (if any) is gone: free */
        free(s_m);
        free(s_v);
        s_m = NULL;
        s_v = NULL;
    }
}
