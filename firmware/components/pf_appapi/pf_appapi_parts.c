/*
 * Parts for apps, on the RMT peripheral:
 *  - WS2812 / SK6812 RGB LED strips (two at a time), like Espressif's led_strip component
 *  - IR remote: NEC frames and raw mark/space timings out of the IR LED (G44, 38 kHz),
 *    and a receiver (e.g. a VS1838B module) on a free pin
 * Everything is freed by pf_appapi_reset().
 */
#include <stdlib.h>
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "driver/rmt_rx.h"
#include "driver/rmt_tx.h"
#include "driver/gpio.h"
#include "esp_log.h"
#include "esp_rom_sys.h"
#include "board_pins.h"
#include "pf_appapi.h"

static const char *TAG = "pf_app_parts";

static bool free_pin(int gpio)
{
    switch (gpio) {
    case 1: case 2: case 3: case 4: case 5: case 6: case 13: case 15:
        return true;
    default:
        return false;
    }
}

/* ================= WS2812 strips ================= */

#define MAX_STRIPS 2
#define MAX_LEDS   512
static struct {
    rmt_channel_handle_t ch;
    rmt_encoder_handle_t enc;
    uint8_t *px;            /* 3 or 4 bytes a LED, in wire order */
    int n, bpp, gpio;
    int order;              /* 0 GRB, 1 RGB (bpp 4: GRBW / RGBW) */
} s_strip[MAX_STRIPS];

static void strip_drop(int i)
{
    if (s_strip[i].ch) {
        rmt_disable(s_strip[i].ch);
        rmt_del_channel(s_strip[i].ch);
    }
    if (s_strip[i].enc) {
        rmt_del_encoder(s_strip[i].enc);
    }
    if (s_strip[i].ch) {
        gpio_reset_pin((gpio_num_t)s_strip[i].gpio);
    }
    free(s_strip[i].px);
    memset(&s_strip[i], 0, sizeof(s_strip[i]));
}

int pf_app_strip_new(int gpio, int n, int bpp, int order)
{
    if (!free_pin(gpio) || n < 1 || n > MAX_LEDS || (bpp != 3 && bpp != 4)) {
        return -ESP_ERR_INVALID_ARG;
    }
    int i = 0;
    while (i < MAX_STRIPS && s_strip[i].ch) {
        i++;
    }
    if (i == MAX_STRIPS) {
        return -ESP_ERR_NO_MEM;
    }
    s_strip[i].px = calloc(n, bpp);
    if (!s_strip[i].px) {
        return -ESP_ERR_NO_MEM;
    }
    rmt_tx_channel_config_t tc = {
        .gpio_num = gpio,
        .clk_src = RMT_CLK_SRC_DEFAULT,
        .resolution_hz = 10000000,              /* 0.1 us ticks */
        .mem_block_symbols = 48,            /* one RMT block on the S3 */
        .trans_queue_depth = 2,
    };
    /* WS2812: 0 = 0.3 us high + 0.9 us low, 1 = 0.9 us high + 0.3 us low, MSB first */
    rmt_bytes_encoder_config_t bc = {
        .bit0 = {.level0 = 1, .duration0 = 3, .level1 = 0, .duration1 = 9},
        .bit1 = {.level0 = 1, .duration0 = 9, .level1 = 0, .duration1 = 3},
        .flags.msb_first = 1,
    };
    esp_err_t err = rmt_new_tx_channel(&tc, &s_strip[i].ch);
    if (err == ESP_OK) {
        err = rmt_new_bytes_encoder(&bc, &s_strip[i].enc);
    }
    if (err == ESP_OK) {
        err = rmt_enable(s_strip[i].ch);
    }
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "strip on G%d: %s", gpio, esp_err_to_name(err));
        s_strip[i].gpio = gpio;
        strip_drop(i);
        return -err;
    }
    s_strip[i].n = n;
    s_strip[i].bpp = bpp;
    s_strip[i].gpio = gpio;
    s_strip[i].order = order;
    return i + 1;
}

static bool strip_ok(int id)
{
    return id >= 1 && id <= MAX_STRIPS && s_strip[id - 1].ch;
}

esp_err_t pf_app_strip_set(int id, int index, uint8_t r, uint8_t g, uint8_t b, uint8_t w)
{
    if (!strip_ok(id) || index < 0 || index >= s_strip[id - 1].n) {
        return ESP_ERR_INVALID_ARG;
    }
    uint8_t *p = s_strip[id - 1].px + index * s_strip[id - 1].bpp;
    if (s_strip[id - 1].order == 0) {
        p[0] = g, p[1] = r;
    } else {
        p[0] = r, p[1] = g;
    }
    p[2] = b;
    if (s_strip[id - 1].bpp == 4) {
        p[3] = w;
    }
    return ESP_OK;
}

esp_err_t pf_app_strip_get(int id, int index, uint8_t rgbw[4])
{
    if (!strip_ok(id) || index < 0 || index >= s_strip[id - 1].n) {
        return ESP_ERR_INVALID_ARG;
    }
    const uint8_t *p = s_strip[id - 1].px + index * s_strip[id - 1].bpp;
    rgbw[0] = s_strip[id - 1].order == 0 ? p[1] : p[0];
    rgbw[1] = s_strip[id - 1].order == 0 ? p[0] : p[1];
    rgbw[2] = p[2];
    rgbw[3] = s_strip[id - 1].bpp == 4 ? p[3] : 0;
    return ESP_OK;
}

int pf_app_strip_len(int id)
{
    return strip_ok(id) ? s_strip[id - 1].n : 0;
}

esp_err_t pf_app_strip_refresh(int id)
{
    if (!strip_ok(id)) {
        return ESP_ERR_INVALID_ARG;
    }
    rmt_transmit_config_t xc = {.loop_count = 0};
    esp_err_t err = rmt_transmit(s_strip[id - 1].ch, s_strip[id - 1].enc, s_strip[id - 1].px,
                                 s_strip[id - 1].n * s_strip[id - 1].bpp, &xc);
    if (err == ESP_OK) {
        err = rmt_tx_wait_all_done(s_strip[id - 1].ch, 1000);
    }
    esp_rom_delay_us(80);                       /* >= 50 us low: the LEDs latch */
    return err;
}

esp_err_t pf_app_strip_clear(int id)
{
    if (!strip_ok(id)) {
        return ESP_ERR_INVALID_ARG;
    }
    memset(s_strip[id - 1].px, 0, s_strip[id - 1].n * s_strip[id - 1].bpp);
    return pf_app_strip_refresh(id);
}

esp_err_t pf_app_strip_del(int id)
{
    if (!strip_ok(id)) {
        return ESP_ERR_INVALID_ARG;
    }
    strip_drop(id - 1);
    return ESP_OK;
}

/* ================= IR ================= */

static rmt_channel_handle_t s_ir_tx;
static rmt_encoder_handle_t s_ir_copy;
static uint32_t s_ir_carrier;

static esp_err_t ir_tx_open(uint32_t carrier_hz)
{
    esp_err_t err = ESP_OK;
    if (!s_ir_tx) {
        rmt_tx_channel_config_t tc = {
            .gpio_num = BOARD_IR_TX,
            .clk_src = RMT_CLK_SRC_DEFAULT,
            .resolution_hz = 1000000,           /* 1 us ticks */
            .mem_block_symbols = 48,            /* one RMT block on the S3 */
            .trans_queue_depth = 1,
        };
        rmt_copy_encoder_config_t ec = {};
        err = rmt_new_tx_channel(&tc, &s_ir_tx);
        if (err == ESP_OK) {
            err = rmt_new_copy_encoder(&ec, &s_ir_copy);
        }
        if (err != ESP_OK) {
            return err;
        }
        s_ir_carrier = 0;
    } else {
        rmt_disable(s_ir_tx);
    }
    if (carrier_hz != s_ir_carrier) {
        rmt_carrier_config_t car = {.frequency_hz = carrier_hz, .duty_cycle = 0.33f};
        err = rmt_apply_carrier(s_ir_tx, carrier_hz ? &car : NULL);
        s_ir_carrier = carrier_hz;
    }
    return err == ESP_OK ? rmt_enable(s_ir_tx) : err;
}

/* marks and spaces in us, starting with a mark; up to 255 of them */
esp_err_t pf_app_ir_send_raw(const uint16_t *us, int count, uint32_t carrier_hz)
{
    if (!us || count < 1 || count > 255) {
        return ESP_ERR_INVALID_ARG;
    }
    rmt_symbol_word_t *s = calloc((count + 1) / 2, sizeof(rmt_symbol_word_t));
    if (!s) {
        return ESP_ERR_NO_MEM;
    }
    for (int i = 0; i < count; i += 2) {
        s[i / 2].level0 = 1;
        s[i / 2].duration0 = us[i] > 32767 ? 32767 : us[i];
        s[i / 2].level1 = 0;
        s[i / 2].duration1 = i + 1 < count ? (us[i + 1] > 32767 ? 32767 : us[i + 1]) : 0;
    }
    esp_err_t err = ir_tx_open(carrier_hz ? carrier_hz : 38000);
    if (err == ESP_OK) {
        rmt_transmit_config_t xc = {.loop_count = 0};
        err = rmt_transmit(s_ir_tx, s_ir_copy, s, ((count + 1) / 2) * sizeof(rmt_symbol_word_t), &xc);
        if (err == ESP_OK) {
            err = rmt_tx_wait_all_done(s_ir_tx, 1000);
        }
    }
    free(s);
    return err;
}

/* NEC: 9 ms mark, 4.5 ms space, 32 bits LSB first (560 us mark + 560 / 1690 us space), stop
 * mark. An address > 0xFF is sent as 16 bits (extended NEC); else addr, ~addr. */
esp_err_t pf_app_ir_send_nec(uint16_t addr, uint8_t cmd)
{
    uint16_t us[2 + 64 + 1];
    int n = 0;
    us[n++] = 9000;
    us[n++] = 4500;
    uint32_t a = addr > 0xFF ? addr : (uint32_t)(addr | ((uint8_t)~addr << 8));
    uint32_t data = a | ((uint32_t)cmd << 16) | ((uint32_t)(uint8_t)~cmd << 24);
    for (int i = 0; i < 32; i++) {
        us[n++] = 560;
        us[n++] = (data >> i) & 1 ? 1690 : 560;
    }
    us[n++] = 560;
    return pf_app_ir_send_raw(us, n, 38000);
}

/* ---- receiver ---- */

#define IR_RX_SYMBOLS 128
static rmt_channel_handle_t s_ir_rx;
static QueueHandle_t s_ir_q;
static rmt_symbol_word_t *s_ir_buf;
static int s_ir_rx_gpio = -1;
static bool s_ir_listening;

static bool IRAM_ATTR on_ir_rx(rmt_channel_handle_t ch, const rmt_rx_done_event_data_t *ev, void *arg)
{
    BaseType_t woken = pdFALSE;
    xQueueSendFromISR(s_ir_q, ev, &woken);
    return woken == pdTRUE;
}

esp_err_t pf_app_ir_rx_start(int gpio)
{
    if (!free_pin(gpio)) {
        return ESP_ERR_INVALID_ARG;
    }
    if (s_ir_rx) {
        return gpio == s_ir_rx_gpio ? ESP_OK : ESP_ERR_INVALID_STATE;
    }
    rmt_rx_channel_config_t rc = {
        .gpio_num = gpio,
        .clk_src = RMT_CLK_SRC_DEFAULT,
        .resolution_hz = 1000000,
        .mem_block_symbols = 48,            /* one RMT block on the S3 */
        .flags.invert_in = 0,
    };
    s_ir_q = xQueueCreate(1, sizeof(rmt_rx_done_event_data_t));
    s_ir_buf = calloc(IR_RX_SYMBOLS, sizeof(rmt_symbol_word_t));
    esp_err_t err = s_ir_q && s_ir_buf ? rmt_new_rx_channel(&rc, &s_ir_rx) : ESP_ERR_NO_MEM;
    if (err == ESP_OK) {
        rmt_rx_event_callbacks_t cb = {.on_recv_done = on_ir_rx};
        err = rmt_rx_register_event_callbacks(s_ir_rx, &cb, NULL);
    }
    if (err == ESP_OK) {
        err = rmt_enable(s_ir_rx);
    }
    if (err != ESP_OK) {
        pf_app_ir_rx_stop();
        return err;
    }
    s_ir_rx_gpio = gpio;
    return ESP_OK;
}

/* raw timings (us), marks and spaces alternating, starting with a mark; returns how
 * many, 0 on timeout, < 0 on error. Receiver modules output low for a mark. */
int pf_app_ir_rx_raw(uint16_t *out, int max, int timeout_ms)
{
    if (!s_ir_rx || !out || max < 2) {
        return -ESP_ERR_INVALID_STATE;
    }
    if (!s_ir_listening) {
        rmt_receive_config_t cfg = {
            .signal_range_min_ns = 1250,        /* shorter pulses are noise */
            .signal_range_max_ns = 12000000,    /* a 12 ms quiet ends the frame */
        };
        xQueueReset(s_ir_q);
        if (rmt_receive(s_ir_rx, s_ir_buf, IR_RX_SYMBOLS * sizeof(rmt_symbol_word_t), &cfg) != ESP_OK) {
            return -ESP_FAIL;
        }
        s_ir_listening = true;
    }
    rmt_rx_done_event_data_t ev;
    if (xQueueReceive(s_ir_q, &ev, pdMS_TO_TICKS(timeout_ms > 0 ? timeout_ms : 0)) != pdTRUE) {
        return 0;                               /* still listening: the next call goes on */
    }
    s_ir_listening = false;
    int n = 0;
    for (size_t i = 0; i < ev.num_symbols && n + 1 < max; i++) {
        if (ev.received_symbols[i].duration0) {
            out[n++] = ev.received_symbols[i].duration0;
        }
        if (ev.received_symbols[i].duration1 && n < max) {
            out[n++] = ev.received_symbols[i].duration1;
        }
    }
    return n;
}

static bool near(uint16_t v, uint16_t want)
{
    return v > want * 7 / 10 && v < want * 13 / 10;
}

/* 1 = a NEC frame (addr: 8 bits, or 16 for extended NEC), 2 = a repeat code, 0 = timeout /
 * something else, < 0 = error */
int pf_app_ir_rx_nec(uint16_t *addr, uint8_t *cmd, int timeout_ms)
{
    uint16_t t[IR_RX_SYMBOLS * 2];
    int n = pf_app_ir_rx_raw(t, IR_RX_SYMBOLS * 2, timeout_ms);
    if (n <= 0) {
        return n;
    }
    if (n >= 3 && near(t[0], 9000) && near(t[1], 2250)) {
        return 2;                               /* repeat: the key is held */
    }
    if (n < 66 || !near(t[0], 9000) || !near(t[1], 4500)) {
        return 0;
    }
    uint32_t data = 0;
    for (int i = 0; i < 32; i++) {
        uint16_t space = t[3 + i * 2];
        if (near(space, 1690)) {
            data |= 1u << i;
        } else if (!near(space, 560)) {
            return 0;
        }
    }
    uint8_t a = data & 0xFF, na = (data >> 8) & 0xFF, c = (data >> 16) & 0xFF, nc = (data >> 24) & 0xFF;
    if ((uint8_t)~c != nc) {
        return 0;
    }
    if (addr) {
        *addr = (uint8_t)~a == na ? a : (uint16_t)(data & 0xFFFF);
    }
    if (cmd) {
        *cmd = c;
    }
    return 1;
}

void pf_app_ir_rx_stop(void)
{
    if (s_ir_rx) {
        rmt_disable(s_ir_rx);
        rmt_del_channel(s_ir_rx);
        s_ir_rx = NULL;
    }
    if (s_ir_rx_gpio >= 0) {
        gpio_reset_pin((gpio_num_t)s_ir_rx_gpio);
        s_ir_rx_gpio = -1;
    }
    if (s_ir_q) {
        vQueueDelete(s_ir_q);
        s_ir_q = NULL;
    }
    free(s_ir_buf);
    s_ir_buf = NULL;
    s_ir_listening = false;
}

void pf_app_parts_reset(void)
{
    for (int i = 0; i < MAX_STRIPS; i++) {
        strip_drop(i);
    }
    if (s_ir_tx) {
        rmt_disable(s_ir_tx);
        rmt_del_channel(s_ir_tx);
        s_ir_tx = NULL;
        gpio_reset_pin(BOARD_IR_TX);
    }
    if (s_ir_copy) {
        rmt_del_encoder(s_ir_copy);
        s_ir_copy = NULL;
    }
    pf_app_ir_rx_stop();
}
