/*
 * Tools > Ports: serial terminal (Grove UART), I2C scan, I2C register explorer,
 * GPIO tester (input / output / ADC / PWM / servo) and a 2-channel logic analyzer.
 * Grove port (HY2.0-4P): G1 and G2. Everything is set up on open and released on close.
 */
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "driver/gpio.h"
#include "driver/i2c_master.h"
#include "driver/ledc.h"
#include "driver/uart.h"
#include "esp_cpu.h"
#include "esp_rom_sys.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "hal/gpio_ll.h"
#include "soc/gpio_struct.h"
#include "board_pins.h"
#include "pf_board.h"
#include "ui_priv.h"
#include "ui_tools.h"

static const char *TAG = "tools_ports";

static const int GROVE[2] = {BOARD_GROVE_G1, BOARD_GROVE_G2};

/* ---------- serial terminal ---------- */

#define TERM_ROWS 8
#define TERM_COLS PF_UI_COLS

typedef struct {
    char line[TERM_ROWS][TERM_COLS + 1];
    int cur, col, esc;
} term_t;

static void term_newline(term_t *t)
{
    t->cur = (t->cur + 1) % TERM_ROWS;
    memset(t->line[t->cur], 0, TERM_COLS + 1);
    t->col = 0;
}

static void term_put(term_t *t, char c)
{
    if (t->col >= TERM_COLS) {
        term_newline(t);
    }
    t->line[t->cur][t->col++] = c;
}

static void term_feed(term_t *t, const uint8_t *p, int n, bool hex)
{
    for (int i = 0; i < n; i++) {
        uint8_t c = p[i];
        if (hex) {
            if (t->col > TERM_COLS - 3) {
                term_newline(t);
            }
            snprintf(t->line[t->cur] + t->col, 4, "%02X ", c);
            t->col += 3;
        } else if (t->esc) {                   /* skip ANSI sequences: ESC [ ... letter */
            if (isalpha(c)) {
                t->esc = 0;
            }
        } else if (c == 0x1b) {
            t->esc = 1;
        } else if (c == '\n') {
            term_newline(t);
        } else if (c == '\r') {
            /* CR LF: the LF starts the line */
        } else if (c == '\t') {
            term_put(t, ' ');
        } else {
            term_put(t, c >= 0x20 && c < 0x7f ? (char)c : '.');
        }
    }
}

static void term_draw(const term_t *t)
{
    for (int i = 0; i < TERM_ROWS; i++) {
        int idx = (t->cur + 1 + i) % TERM_ROWS;
        pf_ui_line(ROW_FIRST + i, C_FG, C_BG, t->line[idx]);
    }
}

static const int BAUDS[] = {9600, 19200, 38400, 57600, 115200, 230400, 460800, 921600};
static const char *const ENDS[] = {"CR LF", "LF", "CR", "none"};

static void term_run(int baud, bool swap, int end, bool hex)
{
    const uart_port_t port = UART_NUM_1;
    uart_config_t uc = {.baud_rate = baud, .data_bits = UART_DATA_8_BITS, .parity = UART_PARITY_DISABLE,
                        .stop_bits = UART_STOP_BITS_1, .flow_ctrl = UART_HW_FLOWCTRL_DISABLE,
                        .source_clk = UART_SCLK_DEFAULT};
    int tx = swap ? BOARD_GROVE_G1 : BOARD_GROVE_G2, rx = swap ? BOARD_GROVE_G2 : BOARD_GROVE_G1;
    if (uart_driver_install(port, 1024, 0, 0, NULL, 0) != ESP_OK) {
        const char *l[] = {"Could not start the UART"};
        message("Serial terminal", l, 1, C_ERR);
        return;
    }
    uart_param_config(port, &uc);
    uart_set_pin(port, tx, rx, UART_PIN_NO_CHANGE, UART_PIN_NO_CHANGE);
    term_t *t = calloc(1, sizeof(term_t));
    uint8_t *rxb = malloc(256);
    char in[64] = "";
    size_t il = 0;
    char ttl[PF_UI_COLS + 1];
    snprintf(ttl, sizeof(ttl), "Serial %d", baud);
    title(ttl);
    clear_body();
    hint(" Enter: send line   Esc: back");
    pf_kbd_flush();
    bool dirty = true;
    uint32_t rx_count = 0, tx_count = 0;
    while (t && rxb) {
        int n = uart_read_bytes(port, rxb, 256, pdMS_TO_TICKS(20));
        if (n > 0) {
            term_feed(t, rxb, n, hex);
            rx_count += n;
            dirty = true;
        }
        if (dirty) {
            term_draw(t);
            char l[PF_UI_COLS + 1];
            snprintf(l, sizeof(l), ">%.27s_", il > 26 ? in + il - 26 : in);
            pf_ui_line(ROW_STATUS, PF_WHITE, C_FIELD, l);
            dirty = false;
        }
        pf_key_t k;
        if (!pf_kbd_get(&k, 0)) {
            continue;
        }
        dirty = true;
        if (k.key == PF_KEY_ESC || k.key == PF_KEY_G0) {
            break;
        } else if (k.key == PF_KEY_ENTER) {
            static const char *const eol[] = {"\r\n", "\n", "\r", ""};
            uart_write_bytes(port, in, il);
            uart_write_bytes(port, eol[end], strlen(eol[end]));
            tx_count += il + strlen(eol[end]);
            il = 0;
            in[0] = '\0';
        } else if (k.key == PF_KEY_BACKSPACE) {
            if (il) {
                in[--il] = '\0';
            }
        } else if (k.key >= 0x20 && k.key < 0x7f && il + 1 < sizeof(in)) {
            in[il++] = (char)k.key;
            in[il] = '\0';
        }
    }
    free(t);
    free(rxb);
    uart_driver_delete(port);
    gpio_reset_pin(BOARD_GROVE_G1);
    gpio_reset_pin(BOARD_GROVE_G2);
    ESP_LOGI(TAG, "serial: rx %lu tx %lu", (unsigned long)rx_count, (unsigned long)tx_count);
}

void tool_serial(void)
{
    static int bi = 4, end = 0;
    static bool swap = false, hex = false;
    int sel = 4;
    while (1) {
        char r[5][PF_UI_COLS + 1], v[16];
        snprintf(v, sizeof(v), "%d", BAUDS[bi]);
        ui_row(r[0], sizeof(r[0]), ROW_PICK, "Baud", v);
        ui_row(r[1], sizeof(r[1]), ROW_PICK, "TX / RX", swap ? "G1 / G2" : "G2 / G1");
        ui_row(r[2], sizeof(r[2]), ROW_PICK, "Line end", ENDS[end]);
        ui_row(r[3], sizeof(r[3]), ROW_PICK, "Show as", hex ? "hex" : "text");
        ui_row(r[4], sizeof(r[4]), ROW_GO, "Open terminal", NULL);
        const char *items[] = {r[0], r[1], r[2], r[3], r[4], "\x02", "\x02" "Grove: 3.3 V logic only"};
        int pick = list_menu("Serial terminal", items, 7, &sel, " Enter: select  Esc: back", NULL);
        switch (pick) {
        case 0: bi = ui_wrap(bi, ui_list_dir(), 8); break;
        case 1: swap = !swap; break;
        case 2: end = ui_wrap(end, ui_list_dir(), 4); break;
        case 3: hex = !hex; break;
        case 4: term_run(BAUDS[bi], swap, end, hex); break;
        default: return;
        }
    }
}

/* ---------- I2C: buses ---------- */

static const char *i2c_name(uint8_t a)
{
    switch (a) {
    case 0x18: return "ES8311 audio codec";
    case 0x34: return "TCA8418 keyboard";
    case 0x68: case 0x69: return "BMI270 / IMU";
    case 0x3C: case 0x3D: return "OLED display?";
    case 0x40: return "INA219 / sensor?";
    case 0x44: case 0x45: return "SHT3x temp/hum?";
    case 0x48: return "ADS1115 / temp?";
    case 0x51: return "RTC (PCF8563)?";
    case 0x57: return "EEPROM?";
    case 0x5A: return "MLX90614 / touch?";
    case 0x5C: return "BH1750 / AM2320?";
    case 0x62: return "SCD4x CO2?";
    case 0x70: return "TCA9548 hub?";
    case 0x76: case 0x77: return "BMP280 / BME280?";
    default: return "";
    }
}

/* the Grove bus is made for one tool and removed after */
static i2c_master_bus_handle_t grove_bus(void)
{
    i2c_master_bus_config_t bc = {
        .i2c_port = I2C_NUM_1, .sda_io_num = BOARD_GROVE_G2, .scl_io_num = BOARD_GROVE_G1,
        .clk_source = I2C_CLK_SRC_DEFAULT, .glitch_ignore_cnt = 7, .flags.enable_internal_pullup = true,
    };
    i2c_master_bus_handle_t bus = NULL;
    if (i2c_new_master_bus(&bc, &bus) != ESP_OK) {
        return NULL;
    }
    return bus;
}

static int probe_all(i2c_master_bus_handle_t bus, uint8_t *out, int max)
{
    int n = 0;
    for (uint8_t a = 0x08; a < 0x78 && n < max; a++) {
        if (i2c_master_probe(bus, a, 20) == ESP_OK) {
            out[n++] = a;
        }
    }
    return n;
}

static uint8_t s_ext[32], s_in[16];
static int s_ne, s_ni;

static void fill_scan(char l[][PF_UI_COLS + 1], int *n)
{
    int i = 0;
    snprintf(l[i++], PF_UI_COLS + 1, "Grove (G1 SCL, G2 SDA):");
    if (s_ne == 0) {
        snprintf(l[i++], PF_UI_COLS + 1, "  nothing found");
    }
    for (int k = 0; k < s_ne && i < INFO_MAX - 6; k++) {
        snprintf(l[i++], PF_UI_COLS + 1, "  0x%02X %.21s", s_ext[k], i2c_name(s_ext[k]));
    }
    l[i++][0] = '\0';
    snprintf(l[i++], PF_UI_COLS + 1, "Internal (G8 SDA, G9 SCL):");
    for (int k = 0; k < s_ni && i < INFO_MAX; k++) {
        snprintf(l[i++], PF_UI_COLS + 1, "  0x%02X %.21s", s_in[k], i2c_name(s_in[k]));
    }
    *n = i;
}

void tool_i2c_scan(void)
{
    title("I2C scan");
    clear_body();
    status(C_WARN, "Scanning...");
    i2c_master_bus_handle_t bus = grove_bus();
    s_ne = bus ? probe_all(bus, s_ext, sizeof(s_ext)) : 0;
    if (bus) {
        i2c_del_master_bus(bus);
    }
    s_ni = pf_board_i2c_scan(s_in, sizeof(s_in));
    info_screen("I2C scan", fill_scan);
}

/* ---------- I2C registers ---------- */

typedef struct {
    i2c_master_dev_handle_t dev;
    bool internal;
    uint8_t addr;
    uint8_t regs[256];
    bool ok[256];
    bool loaded[256];
    int base, cur;               /* first shown row (x8), selected register */
} regx_t;

static void regx_read(regx_t *x, int from, int count)
{
    for (int r = from; r < from + count && r < 256; r++) {
        uint8_t reg = (uint8_t)r, v = 0;
        x->ok[r] = i2c_master_transmit_receive(x->dev, &reg, 1, &v, 1, 50) == ESP_OK;
        x->regs[r] = v;
        x->loaded[r] = true;
    }
}

static void regx_draw(regx_t *x)
{
    for (int row = 0; row < 7; row++) {
        int r0 = x->base + row * 8;
        char l[PF_UI_COLS + 1];
        int o = snprintf(l, sizeof(l), "%02X:", r0);
        for (int c = 0; c < 8; c++) {
            int r = r0 + c;
            o += snprintf(l + o, sizeof(l) - o, " ");
            if (r < 256) {
                if (x->ok[r]) {
                    o += snprintf(l + o, sizeof(l) - o, "%02X", x->regs[r]);
                } else {
                    o += snprintf(l + o, sizeof(l) - o, "--");
                }
            }
        }
        pf_ui_line(ROW_FIRST + row, C_FG, C_BG, l);
        if (x->cur >= r0 && x->cur < r0 + 8) {
            int c = x->cur - r0;
            char cell[3];
            snprintf(cell, sizeof(cell), x->ok[x->cur] ? "%02X" : "--", x->regs[x->cur]);
            pf_ui_text_aa((4 + c * 3) * pf_font_s.w, (ROW_FIRST + row) * PF_UI_ROW_H, &pf_font_s, C_BG, C_ACCENT, cell);
        }
    }
    uint8_t v = x->regs[x->cur];
    char l[PF_UI_COLS + 1];
    snprintf(l, sizeof(l), " reg 0x%02X = 0x%02X  %d  %c%c%c%c%c%c%c%c", x->cur, v, v, v & 0x80 ? '1' : '0',
             v & 0x40 ? '1' : '0', v & 0x20 ? '1' : '0', v & 0x10 ? '1' : '0', v & 8 ? '1' : '0', v & 4 ? '1' : '0',
             v & 2 ? '1' : '0', v & 1 ? '1' : '0');
    status(C_INFO, l);
}

static void regx_run(regx_t *x)
{
    char ttl[PF_UI_COLS + 1];
    snprintf(ttl, sizeof(ttl), "I2C 0x%02X %s", x->addr, x->internal ? "int" : "Grove");
    title(ttl);
    clear_body();
    hint(" Enter:edit r:reload Esc:back");
    status(C_WARN, "Reading...");
    regx_read(x, 0, 64);
    pf_kbd_flush();
    while (1) {
        if (x->cur < x->base) {
            x->base = x->cur / 8 * 8;
        } else if (x->cur >= x->base + 56) {
            x->base = x->cur / 8 * 8 - 48;
        }
        /* read rows as they come into view */
        for (int r = x->base; r < x->base + 56 && r < 256; r += 8) {
            if (!x->loaded[r]) {
                regx_read(x, r, 8);
            }
        }
        regx_draw(x);
        pf_key_t k;
        while (!pf_kbd_get(&k, portMAX_DELAY)) {
        }
        if (k_back(&k)) {
            return;
        } else if (k_left(&k) && x->cur > 0) {
            x->cur--;
        } else if (k_right(&k) && x->cur < 255) {
            x->cur++;
        } else if (k_up(&k)) {
            x->cur = x->cur >= 8 ? x->cur - 8 : 0;
        } else if (k_down(&k)) {
            x->cur = x->cur <= 247 ? x->cur + 8 : 255;
        } else if (k.key == 'r' || k.key == 'R') {
            status(C_WARN, "Reading...");
            regx_read(x, x->base, 56);
        } else if (k_enter(&k)) {
            char v[8];
            snprintf(v, sizeof(v), "%02X", x->regs[x->cur]);
            char prompt[PF_UI_COLS + 1];
            snprintf(prompt, sizeof(prompt), "New value for reg 0x%02X (hex)", x->cur);
            bool go = text_input("I2C write", prompt, v, sizeof(v), false);
            unsigned val;
            if (go && sscanf(v, "%x", &val) == 1 && val <= 0xFF &&
                (!x->internal || confirm("I2C write", "This chip runs the Cardputer.", "Write anyway?"))) {
                uint8_t b[2] = {(uint8_t)x->cur, (uint8_t)val};
                bool ok = i2c_master_transmit(x->dev, b, 2, 50) == ESP_OK;
                regx_read(x, x->cur, 1);
                title(ttl);
                clear_body();
                hint(" Enter:edit r:reload Esc:back");
                if (!ok) {
                    status(C_ERR, "Write failed (no ACK)");
                    vTaskDelay(pdMS_TO_TICKS(800));
                }
            } else {
                title(ttl);
                clear_body();
                hint(" Enter:edit r:reload Esc:back");
            }
        }
    }
}

void tool_i2c_explorer(void)
{
    int bus_sel = 0;
    char r0[PF_UI_COLS + 1], r1[PF_UI_COLS + 1];
    ui_row(r0, sizeof(r0), ROW_GO, "Grove port", "G1/G2");
    ui_row(r1, sizeof(r1), ROW_GO, "Internal bus", "G8/G9");
    const char *bi[] = {r0, r1};
    int b = list_menu("I2C registers", bi, 2, &bus_sel, " Enter: scan  Esc: back", NULL);
    if (b < 0) {
        return;
    }
    title("I2C registers");
    clear_body();
    status(C_WARN, "Scanning...");
    i2c_master_bus_handle_t bus = b == 0 ? grove_bus() : pf_board_i2c_bus();
    if (!bus) {
        const char *l[] = {"Could not open the bus"};
        message("I2C registers", l, 1, C_ERR);
        return;
    }
    uint8_t found[32];
    int n = probe_all(bus, found, sizeof(found));
    if (n == 0) {
        if (b == 0) {
            i2c_del_master_bus(bus);
        }
        const char *l[] = {"No device answered", "", "Check the wiring and power"};
        message("I2C registers", l, 3, C_WARN);
        return;
    }
    char rows[32][PF_UI_COLS + 1];
    const char *items[32];
    for (int i = 0; i < n; i++) {
        char a[8];
        snprintf(a, sizeof(a), "0x%02X", found[i]);
        ui_row(rows[i], sizeof(rows[i]), ROW_GO, a, i2c_name(found[i]));
        items[i] = rows[i];
    }
    int sel = 0;
    while (1) {
        int pick = list_menu("I2C registers", items, n, &sel, " Enter: open  Esc: back", NULL);
        if (pick < 0) {
            break;
        }
        regx_t *x = calloc(1, sizeof(regx_t));
        if (!x) {
            break;
        }
        i2c_device_config_t dc = {.dev_addr_length = I2C_ADDR_BIT_LEN_7, .device_address = found[pick],
                                  .scl_speed_hz = 100000};
        if (i2c_master_bus_add_device(bus, &dc, &x->dev) == ESP_OK) {
            x->internal = b == 1;
            x->addr = found[pick];
            regx_run(x);
            i2c_master_bus_rm_device(x->dev);
        }
        free(x);
    }
    if (b == 0) {
        i2c_del_master_bus(bus);
    }
}

/* ---------- GPIO tester ---------- */

/* Grove G1/G2 and the top 14-pin header (Cap-Bus). Not offered: G8/G9 (the internal
 * I2C: keyboard, codec, IMU) and G14/G39/G40 (shared with the SD card). */
static const int GPINS[] = {BOARD_GROVE_G1, BOARD_GROVE_G2, BOARD_EXT_G3, BOARD_EXT_G4,
                            BOARD_EXT_SPI_CS, BOARD_EXT_G6, BOARD_EXT_UART_TX, BOARD_EXT_UART_RX};
static const char *const GPIN_NAMES[] = {"G1 Grove", "G2 Grove", "G3 top", "G4 top",
                                         "G5 top", "G6 top", "G13 top", "G15 top"};
#define GPIN_N ((int)(sizeof(GPINS) / sizeof(GPINS[0])))

/* input edges, counted in the interrupt (a press between two screen refreshes still
 * counts); a switch bounces for a few ms, so changes closer than 20 ms are one */
static volatile int g_isr_edges;
static volatile int64_t g_isr_at;
static void IRAM_ATTR gpio_edge_isr(void *arg)
{
    int64_t now = esp_timer_get_time();
    if (now - g_isr_at > 20000) {
        g_isr_edges++;
    }
    g_isr_at = now;
}

enum { G_IN, G_OUT, G_ADC, G_PWM, G_SERVO };
static const char *const GMODES[] = {"Input", "Output", "Voltage (ADC)", "PWM", "Servo"};

static void pwm_start(int pin, int hz, int duty_pct, bool servo, int angle)
{
    ledc_timer_config_t t = {.speed_mode = LEDC_LOW_SPEED_MODE, .duty_resolution = LEDC_TIMER_14_BIT,
                             .timer_num = LEDC_TIMER_2, .freq_hz = servo ? 50 : hz, .clk_cfg = LEDC_AUTO_CLK};
    if (!servo && hz > 4000) {
        t.duty_resolution = LEDC_TIMER_10_BIT;
    }
    ledc_timer_config(&t);
    uint32_t max = (1u << t.duty_resolution) - 1;
    uint32_t duty = servo ? (uint32_t)((500 + angle * 2000 / 180) * (uint64_t)max / 20000) : max * duty_pct / 100;
    ledc_channel_config_t c = {.gpio_num = pin, .speed_mode = LEDC_LOW_SPEED_MODE, .channel = LEDC_CHANNEL_2,
                               .timer_sel = LEDC_TIMER_2, .duty = duty};
    ledc_channel_config(&c);
}

static void pwm_stop(int pin)
{
    ledc_stop(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_2, 0);
    gpio_reset_pin(pin);
}

/* the live value line, refreshed every second by list_menu */
static int g_pin, g_mode;
static char *g_live;
static void gpio_refresh(void)
{
    char t[PF_UI_COLS + 1];
    if (g_mode == G_IN) {
        int lv = gpio_get_level(g_pin);
        snprintf(t, sizeof(t), "\x02Now: %s   changes: %d", lv ? "HIGH" : "LOW", g_isr_edges);
    } else if (g_mode == G_ADC) {
        int mv = 0;
        esp_err_t e = pf_board_adc_mv(g_pin, &mv);
        if (e == ESP_OK) {
            snprintf(t, sizeof(t), "\x02Now: %d.%03d V", mv / 1000, mv % 1000);
        } else {
            snprintf(t, sizeof(t), "\x02%s", e == ESP_ERR_INVALID_ARG ? "No ADC on this pin" : "ADC read failed");
        }
    } else {
        t[0] = '\x02';
        t[1] = '\0';
    }
    if (strcmp(t, g_live) != 0) {
        strcpy(g_live, t);
        ui_list_dirty();
    }
}

void tool_gpio(void)
{
    static int pi = 0, mode = G_IN, pull = 1, hz_i = 3, duty = 50, angle = 90;
    static const int HZ[] = {1, 10, 100, 1000, 5000, 10000, 40000};
    static const char *const PULLS[] = {"none", "up", "down"};
    int sel = 0;
    int pin = GPINS[pi];
    bool out_level = false;
    g_isr_edges = 0;
    while (1) {
        pin = GPINS[pi];
        /* apply the mode */
        gpio_reset_pin(pin);
        if (mode == G_IN) {
            gpio_set_direction(pin, GPIO_MODE_INPUT);
            gpio_set_pull_mode(pin, pull == 1 ? GPIO_PULLUP_ONLY : pull == 2 ? GPIO_PULLDOWN_ONLY : GPIO_FLOATING);
            gpio_set_intr_type(pin, GPIO_INTR_ANYEDGE);
            /* the ISR service is installed by the keyboard driver at boot */
            gpio_isr_handler_add(pin, gpio_edge_isr, NULL);
            gpio_intr_enable(pin);
        } else if (mode == G_OUT) {
            gpio_set_direction(pin, GPIO_MODE_OUTPUT);
            gpio_set_level(pin, out_level);
        } else if (mode == G_PWM || mode == G_SERVO) {
            pwm_start(pin, HZ[hz_i], duty, mode == G_SERVO, angle);
        }
        char r[5][PF_UI_COLS + 1], v[20], live[PF_UI_COLS + 1] = "\x02";
        ui_row(r[0], sizeof(r[0]), ROW_PICK, "Pin", GPIN_NAMES[pi]);
        ui_row(r[1], sizeof(r[1]), ROW_PICK, "Mode", GMODES[mode]);
        int n = 2;
        if (mode == G_IN) {
            ui_row(r[n++], sizeof(r[0]), ROW_PICK, "Pull", PULLS[pull]);
        } else if (mode == G_OUT) {
            ui_row(r[n++], sizeof(r[0]), ROW_PICK, "Level", out_level ? "HIGH" : "LOW");
        } else if (mode == G_PWM) {
            snprintf(v, sizeof(v), "%d Hz", HZ[hz_i]);
            ui_row(r[n++], sizeof(r[0]), ROW_PICK, "Frequency", v);
            snprintf(v, sizeof(v), "%d%%", duty);
            ui_row(r[n++], sizeof(r[0]), ROW_PICK, "Duty", v);
        } else if (mode == G_SERVO) {
            snprintf(v, sizeof(v), "%d deg", angle);
            ui_row(r[n++], sizeof(r[0]), ROW_PICK, "Angle", v);
        }
        const char *items[8];
        for (int i = 0; i < n; i++) {
            items[i] = r[i];
        }
        items[n] = "\x02";
        items[n + 1] = live;
        items[n + 2] = "\x02" "3.3 V max. Esc: back (pin reset)";
        g_pin = pin;
        g_mode = mode;
        g_live = live;
        gpio_refresh();
        ui_list_refresh_ms(100);
        int pick = list_menu("GPIO tester", items, n + 3, &sel, " Enter/<>: change  Esc: back", gpio_refresh);
        if (mode == G_IN) {
            gpio_intr_disable(pin);
            gpio_isr_handler_remove(pin);
        }
        if (mode == G_PWM || mode == G_SERVO) {
            pwm_stop(pin);
        }
        if (pick < 0) {
            break;
        }
        const int d = ui_list_dir();
        if (pick == 0) {
            pi = ui_wrap(pi, d, GPIN_N);
            gpio_reset_pin(pin);
            g_isr_edges = 0;
        } else if (pick == 1) {
            mode = ui_wrap(mode, d, 5);
            g_isr_edges = 0;
        } else if (pick == 2) {
            if (mode == G_IN) {
                pull = ui_wrap(pull, d, 3);
            } else if (mode == G_OUT) {
                out_level = !out_level;
            } else if (mode == G_PWM) {
                hz_i = ui_wrap(hz_i, d, 7);
            } else if (mode == G_SERVO) {
                angle = ui_wrap(angle / 15, d, 13) * 15;      /* 0..180 in 15s */
            }
        } else if (pick == 3 && mode == G_PWM) {
            duty = ui_wrap(duty / 10, d, 11) * 10;           /* 0..100 in 10s */
        }
    }
    gpio_reset_pin(pin);
}

/* ---------- logic analyzer: G1 and G2 ---------- */

#define LA_N 4096
static const int LA_RATES[] = {10000, 50000, 100000, 250000, 500000, 1000000};
static const char *const LA_TRIG[] = {"none", "G1 rising", "G1 falling", "G2 rising", "G2 falling"};

static int la_capture(uint8_t *buf, int rate, int trig)
{
    const uint32_t mask1 = 1u << BOARD_GROVE_G1, mask2 = 1u << BOARD_GROVE_G2;
    /* wait for the trigger (up to 5 s, keys still work) */
    if (trig) {
        uint32_t m = trig <= 2 ? mask1 : mask2;
        bool rising = trig == 1 || trig == 3;
        int64_t t0 = esp_timer_get_time();
        uint32_t prev = GPIO.in & m;
        while (1) {
            uint32_t now = GPIO.in & m;
            if (now != prev && (rising ? now != 0 : now == 0)) {
                break;
            }
            prev = now;
            if (esp_timer_get_time() - t0 > 5000000) {
                return -1;
            }
            if (((esp_timer_get_time() - t0) & 0xFFFF) == 0) {
                vTaskDelay(1);
                pf_key_t k;
                if (pf_kbd_get(&k, 0) && k_back(&k)) {
                    return -2;
                }
            }
        }
    }
    uint32_t step = esp_rom_get_cpu_ticks_per_us() * 1000000u / rate;
    bool lock = (int64_t)LA_N * 1000000 / rate < 40000;     /* short captures: no interrupts */
    unsigned irq = 0;
    if (lock) {
        irq = portSET_INTERRUPT_MASK_FROM_ISR();
    }
    uint32_t t = esp_cpu_get_cycle_count();
    for (int i = 0; i < LA_N; i++) {
        uint32_t in = GPIO.in;
        buf[i] = (in & mask1 ? 1 : 0) | (in & mask2 ? 2 : 0);
        t += step;
        while ((int32_t)(esp_cpu_get_cycle_count() - t) < 0) {
        }
    }
    if (lock) {
        portCLEAR_INTERRUPT_MASK_FROM_ISR(irq);
    }
    return 0;
}

static void la_draw(const uint8_t *buf, int start, int zoom, int rate)
{
    const int x0 = 4, w = PF_UI_W - 8;
    const int ys[2] = {2 * PF_UI_ROW_H, 5 * PF_UI_ROW_H};
    const int h = 2 * PF_UI_ROW_H - 4;
    for (int c = 0; c < 2; c++) {
        pf_ui_fill(0, ys[c] - 2, PF_UI_W, h + 6, C_BG);
        int prev = -1;
        for (int px = 0; px < w; px++) {
            int i = start + px * zoom;
            if (i >= LA_N) {
                break;
            }
            int v = (buf[i] >> c) & 1;
            /* any change inside this pixel = a vertical line */
            bool edge = prev >= 0 && v != prev;
            for (int k = 1; k < zoom && i + k < LA_N && !edge; k++) {
                edge = ((buf[i + k] >> c) & 1) != v;
            }
            uint16_t col = c ? C_INFO : C_OK;
            if (edge) {
                pf_ui_fill(x0 + px, ys[c], 1, h, col);
            } else {
                pf_ui_fill(x0 + px, v ? ys[c] : ys[c] + h - 1, 1, 1, col);
            }
            prev = v;
        }
        pf_ui_text_aa(x0, ys[c] - 14 + 2, &pf_font_s, C_DIM, C_BG, c ? "G2" : "G1");
    }
    double us_px = zoom * 1e6 / rate;
    char l[PF_UI_COLS + 1];
    snprintf(l, sizeof(l), " %d/%d  %.1f us per px", start, LA_N, us_px);
    status(C_DIM, l);
}

static void la_view(const uint8_t *buf, int rate)
{
    int start = 0, zoom = 1;
    title("Logic analyzer");
    clear_body();
    hint(" <> move ;. zoom  Esc: back");
    while (1) {
        la_draw(buf, start, zoom, rate);
        pf_key_t k;
        while (!pf_kbd_get(&k, portMAX_DELAY)) {
        }
        int w = (PF_UI_W - 8) * zoom;
        if (k_back(&k)) {
            return;
        } else if (k_left(&k)) {
            start = start - w / 2 < 0 ? 0 : start - w / 2;
        } else if (k_right(&k)) {
            start = start + w / 2 >= LA_N ? start : start + w / 2;
        } else if (k_up(&k) && zoom > 1) {
            zoom /= 2;
        } else if (k_down(&k) && zoom < 16) {
            zoom *= 2;
        }
    }
}

void tool_logic(void)
{
    static int ri = 2, trig = 0;
    int sel = 2;
    uint8_t *buf = malloc(LA_N);
    if (!buf) {
        return;
    }
    while (1) {
        char r[3][PF_UI_COLS + 1], v[16];
        snprintf(v, sizeof(v), "%d kHz", LA_RATES[ri] / 1000);
        ui_row(r[0], sizeof(r[0]), ROW_PICK, "Sample rate", v);
        ui_row(r[1], sizeof(r[1]), ROW_PICK, "Trigger", LA_TRIG[trig]);
        ui_row(r[2], sizeof(r[2]), ROW_GO, "Capture", NULL);
        char info[PF_UI_COLS + 1];
        snprintf(info, sizeof(info), "\x02%d samples = %.1f ms", LA_N, LA_N * 1000.0 / LA_RATES[ri]);
        const char *items[] = {r[0], r[1], r[2], "\x02", info, "\x02" "Inputs: G1, G2 (3.3 V max)"};
        int pick = list_menu("Logic analyzer", items, 6, &sel, " Enter: select  Esc: back", NULL);
        if (pick < 0) {
            break;
        }
        if (pick == 0) {
            ri = ui_wrap(ri, ui_list_dir(), 6);
        } else if (pick == 1) {
            trig = ui_wrap(trig, ui_list_dir(), 5);
        } else if (pick == 2) {
            for (int i = 0; i < 2; i++) {
                gpio_reset_pin(GROVE[i]);
                gpio_set_direction(GROVE[i], GPIO_MODE_INPUT);
            }
            title("Logic analyzer");
            clear_body();
            pf_ui_line(ROW_FIRST + 1, C_WARN, C_BG, trig ? " Waiting for the trigger..." : " Capturing...");
            hint(" Esc: cancel");
            pf_kbd_flush();
            int r2 = la_capture(buf, LA_RATES[ri], trig);
            if (r2 == -1) {
                const char *l[] = {"No trigger in 5 s"};
                message("Logic analyzer", l, 1, C_WARN);
            } else if (r2 == 0) {
                la_view(buf, LA_RATES[ri]);
            }
        }
    }
    free(buf);
    gpio_reset_pin(GROVE[0]);
    gpio_reset_pin(GROVE[1]);
}
