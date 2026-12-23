/*
 * Cardputer ADV keyboard: TCA8418 keypad scanner on the internal I2C bus.
 *
 * Platform plumbing (lesson L04 has the learner write this from the
 * datasheet). Key matrix setup and the 7x8 -> 4x14 remap follow M5Stack's
 * M5Cardputer library (MIT): TCA8418.cpp / Keyboard.h.
 *
 * Flow: TCA8418 queues key events in a FIFO and pulls INT (G11) low ->
 * GPIO ISR notifies the keyboard task -> task drains the FIFO over I2C,
 * tracks modifiers and queues key presses for the UI.
 */
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "driver/gpio.h"
#include "esp_log.h"
#include "board_pins.h"
#include "pf_board.h"
#include "pf_kbd.h"

static const char *TAG = "pf_kbd";

/* TCA8418 registers (datasheet SCPS215) */
#define REG_CFG          0x01
#define REG_INT_STAT     0x02
#define REG_KEY_LCK_EC   0x03
#define REG_KEY_EVENT_A  0x04
#define REG_KP_GPIO_1    0x1D   /* rows R0-R7 into the keypad matrix */
#define REG_KP_GPIO_2    0x1E   /* cols C0-C7 */
#define REG_KP_GPIO_3    0x1F   /* cols C8-C9 */
#define CFG_KE_IEN       0x01   /* key event interrupt enable */
#define INT_K_INT        0x01

/* special values inside the key table */
#define K_SHIFT  0x200
#define K_FN     0x201
#define K_CTRL   0x202
#define K_ALT    0x203
#define K_OPT    0x204
#define K_F(n)   (PF_KEY_F1 + (n) - 1)

typedef struct { uint16_t normal, shift, fn; } keyval_t;

/* 4 rows x 14 columns, as printed on the Cardputer */
static const keyval_t KEYMAP[4][14] = {
    {{'`', '~', PF_KEY_ESC}, {'1', '!', K_F(1)}, {'2', '@', K_F(2)}, {'3', '#', K_F(3)},
     {'4', '$', K_F(4)}, {'5', '%', K_F(5)}, {'6', '^', K_F(6)}, {'7', '&', K_F(7)},
     {'8', '*', K_F(8)}, {'9', '(', K_F(9)}, {'0', ')', K_F(10)}, {'-', '_', K_F(11)},
     {'=', '+', K_F(12)}, {PF_KEY_BACKSPACE, PF_KEY_BACKSPACE, PF_KEY_DELETE}},
    {{PF_KEY_TAB, PF_KEY_TAB, 0}, {'q', 'Q', 0}, {'w', 'W', 0}, {'e', 'E', 0}, {'r', 'R', 0},
     {'t', 'T', 0}, {'y', 'Y', 0}, {'u', 'U', 0}, {'i', 'I', 0}, {'o', 'O', 0}, {'p', 'P', 0},
     {'[', '{', 0}, {']', '}', 0}, {'\\', '|', 0}},
    {{K_FN, K_FN, K_FN}, {K_SHIFT, K_SHIFT, 0}, {'a', 'A', 0}, {'s', 'S', 0}, {'d', 'D', 0},
     {'f', 'F', 0}, {'g', 'G', 0}, {'h', 'H', 0}, {'j', 'J', 0}, {'k', 'K', 0}, {'l', 'L', 0},
     {';', ':', PF_KEY_UP}, {'\'', '"', 0}, {PF_KEY_ENTER, PF_KEY_ENTER, 0}},
    {{K_CTRL, K_CTRL, 0}, {K_OPT, K_OPT, 0}, {K_ALT, K_ALT, 0}, {'z', 'Z', 0}, {'x', 'X', 0},
     {'c', 'C', 0}, {'v', 'V', 0}, {'b', 'B', 0}, {'n', 'N', 0}, {'m', 'M', 0},
     {',', '<', PF_KEY_LEFT}, {'.', '>', PF_KEY_DOWN}, {'/', '?', PF_KEY_RIGHT}, {' ', ' ', 0}},
};

static i2c_master_dev_handle_t s_dev;
static QueueHandle_t s_queue;
/* Apps (pf_appapi): PF_KBD_APP_KEYS sends every key but G0 and Esc to s_app_queue, with
 * releases too; PF_KBD_APP_RAW leaves the TCA8418 to the app (only G0 is read here).
 * G0 and the Esc key (top left) always go to the UI: they stop the app. */
static QueueHandle_t s_app_queue;
static volatile int s_app_mode;
static TaskHandle_t s_task;
static uint8_t s_mods;
static volatile bool s_kbd_mode;          /* Keyboard Mode: Opt+[ ] goes to the computer */
static volatile bool s_g0;

static esp_err_t wr(uint8_t reg, uint8_t val)
{
    uint8_t b[2] = {reg, val};
    return i2c_master_transmit(s_dev, b, 2, 50);
}

static esp_err_t rd(uint8_t reg, uint8_t *val)
{
    return i2c_master_transmit_receive(s_dev, &reg, 1, val, 1, 50);
}

static void IRAM_ATTR on_int(void *arg)
{
    BaseType_t woken = pdFALSE;
    vTaskNotifyGiveFromISR(s_task, &woken);
    portYIELD_FROM_ISR(woken);
}

static void push(uint16_t key, uint8_t row, uint8_t col)
{
    pf_key_t k = {.key = key, .mods = s_mods, .row = row, .col = col, .pressed = 1};
    QueueHandle_t q = s_app_mode == PF_KBD_APP_KEYS && key != PF_KEY_G0 ? s_app_queue : s_queue;
    xQueueSend(q, &k, 0);         /* drop if nobody is keeping up */
}

/* raw FIFO byte: bit7 = pressed, bits6:0 = 1 + row*10 + col (7x8 matrix) */
static void handle_event(uint8_t ev)
{
    bool pressed = ev & 0x80;
    uint8_t code = (ev & 0x7F) - 1;
    uint8_t mr = code / 10, mc = code % 10;
    if (mr >= 7 || mc >= 8) {
        return;
    }
    /* remap to the 4x14 grid (M5Cardputer TCA8418KeyboardReader::remap) */
    uint8_t col = mr * 2 + (mc > 3 ? 1 : 0);
    uint8_t row = mc % 4;
    const keyval_t *kv = &KEYMAP[row][col];

    uint8_t mod = kv->normal == K_SHIFT ? PF_MOD_SHIFT : kv->normal == K_FN ? PF_MOD_FN
                : kv->normal == K_CTRL ? PF_MOD_CTRL : kv->normal == K_ALT ? PF_MOD_ALT
                : kv->normal == K_OPT ? PF_MOD_OPT : 0;
    /* screen turned off with G0: keys stay dead until G0 */
    if (pf_power_locked()) {
        if (!pressed && mod) {
            s_mods &= ~mod;
        }
        return;
    }
    /* any press is activity; the press that turns the screen back on does nothing else */
    bool waking = pressed && pf_power_activity();
    if (mod) {
        s_mods = pressed ? (s_mods | mod) : (s_mods & ~mod);
    }
    /* Fn+[ / Fn+]: speaker volume; Opt+[ / Opt+]: screen brightness. On every screen and
     * in apps too; Opt+[ ] not in Keyboard Mode, where it is the computer's Cmd/Win+[ ] */
    bool vol_key = (s_mods & PF_MOD_FN) != 0;
    bool bright_key = !vol_key && (s_mods & PF_MOD_OPT) && !s_kbd_mode;
    if ((vol_key || bright_key) && !mod && (kv->normal == '[' || kv->normal == ']')) {
        if (pressed && !waking) {
            int dir = kv->normal == ']' ? 1 : -1;
            if (vol_key) {
                pf_volume_step(dir);
            } else {
                pf_power_bright_step(dir);
            }
            pf_key_t k = {.key = PF_KEY_NOTICE, .mods = vol_key ? PF_NOTICE_VOLUME : PF_NOTICE_BRIGHTNESS,
                          .row = 0xFF, .col = 0xFF, .pressed = 1};
            xQueueSend(s_queue, &k, 0);          /* the UI shows the new level */
        }
        return;
    }
    if (s_app_mode == PF_KBD_APP_KEYS && row == 0 && col == 0) {
        /* the Esc key is the UI's: it stops the app */
        if (pressed) {
            pf_key_t k = {.key = PF_KEY_ESC, .mods = s_mods, .row = row, .col = col, .pressed = 1};
            xQueueSend(s_queue, &k, 0);
        }
        return;
    }
    if (s_app_mode == PF_KBD_APP_KEYS) {
        /* an app gets presses and releases of every other key, modifiers included */
        uint16_t key = mod ? 0 : kv->normal;
        if (!mod && (s_mods & PF_MOD_FN) && kv->fn) {
            key = kv->fn;
        } else if (!mod && (s_mods & PF_MOD_SHIFT)) {
            key = kv->shift;
        }
        pf_key_t k = {.key = key, .mods = s_mods, .row = row, .col = col, .pressed = pressed};
        xQueueSend(s_app_queue, &k, 0);
        return;
    }
    if (mod) {
        return;
    }
    if (!pressed || waking) {
        return;
    }
    uint16_t key = kv->normal;
    if ((s_mods & PF_MOD_FN) && kv->fn) {
        key = kv->fn;
    } else if (s_mods & PF_MOD_SHIFT) {
        key = kv->shift;
    }
    push(key, row, col);
}

void pf_kbd_raw_event(uint8_t ev)
{
    /* bits6:0 = 1 + row*10 + col; matrix (0,0) is the Esc key (grid row 0, col 0) */
    if (s_app_mode == PF_KBD_APP_RAW && (ev & 0x80) && (ev & 0x7F) == 1 && s_queue) {
        pf_power_activity();
        pf_key_t k = {.key = PF_KEY_ESC, .mods = 0, .row = 0, .col = 0, .pressed = 1};
        xQueueSend(s_queue, &k, 0);
    }
}

bool pf_kbd_inject(uint16_t key, uint8_t mods)
{
    if (!s_queue) {
        return false;
    }
    if (key != PF_KEY_REDRAW) {
        pf_power_activity();
    }
    /* the key's place on the grid, for apps that look at row / col */
    uint8_t row = 0xFF, col = 0xFF;
    for (int r = 0; r < 4 && row == 0xFF; r++) {
        for (int c = 0; c < 14; c++) {
            const keyval_t *kv = &KEYMAP[r][c];
            if (kv->normal == key || kv->shift == key || (kv->fn && kv->fn == key)) {
                row = r, col = c;
                if (kv->normal != key && kv->shift == key) {
                    mods |= PF_MOD_SHIFT;
                } else if (kv->normal != key && kv->fn == key) {
                    mods |= PF_MOD_FN;
                }
                break;
            }
        }
    }
    pf_key_t k = {.key = key, .mods = mods, .row = row, .col = col, .pressed = 1};
    if (s_app_mode == PF_KBD_APP_KEYS && key != PF_KEY_G0 && key != PF_KEY_ESC && key != PF_KEY_REDRAW) {
        bool ok = xQueueSend(s_app_queue, &k, 0) == pdTRUE;
        k.pressed = 0;
        xQueueSend(s_app_queue, &k, 0);
        return ok;
    }
    if (s_app_mode == PF_KBD_APP_RAW && key != PF_KEY_G0 && key != PF_KEY_ESC) {
        return false;                  /* the app reads the chip itself */
    }
    return xQueueSend(s_queue, &k, 0) == pdTRUE;
}

static void kbd_task(void *arg)
{
    bool g0_prev = false;
    while (1) {
        /* wake on INT, or every 30 ms to poll G0 and catch a missed edge */
        ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(30));

        uint8_t ec = 0;
        while (s_app_mode != PF_KBD_APP_RAW && rd(REG_KEY_LCK_EC, &ec) == ESP_OK && (ec & 0x0F)) {
            uint8_t ev;
            if (rd(REG_KEY_EVENT_A, &ev) != ESP_OK || ev == 0) {
                break;
            }
            handle_event(ev);
        }
        if (s_app_mode != PF_KBD_APP_RAW) {
            wr(REG_INT_STAT, INT_K_INT);   /* clear; stays set if more events arrived */
        }

        bool g0 = gpio_get_level(BOARD_BTN_G0) == 0;
        if (g0 && !g0_prev && !pf_power_activity()) {
            push(PF_KEY_G0, 0xFF, 0xFF);
        }
        g0_prev = g0;
        s_g0 = g0;
    }
}

esp_err_t pf_kbd_init(i2c_master_bus_handle_t bus)
{
    i2c_device_config_t dc = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7,
        .device_address = BOARD_I2C_ADDR_TCA8418,
        .scl_speed_hz = 400000,
    };
    esp_err_t err = i2c_master_bus_add_device(bus, &dc, &s_dev);
    if (err != ESP_OK) {
        return err;
    }

    /* 7 rows x 8 columns keypad, key-event interrupt only */
    err = wr(REG_KP_GPIO_1, 0x7F);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "TCA8418 not responding: %s", esp_err_to_name(err));
        return err;
    }
    wr(REG_KP_GPIO_2, 0xFF);
    wr(REG_KP_GPIO_3, 0x00);
    uint8_t ev, ec;
    while (rd(REG_KEY_LCK_EC, &ec) == ESP_OK && (ec & 0x0F) && rd(REG_KEY_EVENT_A, &ev) == ESP_OK) {
    }
    wr(REG_INT_STAT, 0x03);
    wr(REG_CFG, CFG_KE_IEN);

    s_queue = xQueueCreate(16, sizeof(pf_key_t));
    xTaskCreate(kbd_task, "pf_kbd", 3072, NULL, 6, &s_task);

    gpio_config_t io = {
        .pin_bit_mask = (1ULL << BOARD_KBD_INT) | (1ULL << BOARD_BTN_G0),
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_ENABLE,
    };
    gpio_config(&io);
    gpio_set_intr_type(BOARD_KBD_INT, GPIO_INTR_NEGEDGE);
    gpio_install_isr_service(0);
    gpio_isr_handler_add(BOARD_KBD_INT, on_int, NULL);
    ESP_LOGI(TAG, "keyboard ready");
    return ESP_OK;
}

void pf_kbd_prepare_sleep(void)
{
    gpio_isr_handler_remove(BOARD_KBD_INT);
    if (s_task) {
        vTaskSuspend(s_task);
    }
    uint8_t ev, ec;
    for (int i = 0; i < 32 && rd(REG_KEY_LCK_EC, &ec) == ESP_OK && (ec & 0x0F); i++) {
        rd(REG_KEY_EVENT_A, &ev);
    }
    wr(REG_INT_STAT, 0x03);     /* INT back high, so only a new key pulls it low */
}

static void (*s_notice)(int what);

void pf_kbd_set_notice(void (*fn)(int what))
{
    s_notice = fn;
}

void pf_kbd_keyboard_mode(bool on)
{
    s_kbd_mode = on;
}

bool pf_kbd_get_any(pf_key_t *out, TickType_t wait)
{
    if (!s_queue || xQueueReceive(s_queue, out, wait) != pdTRUE) {
        return false;
    }
    if (out->key == PF_KEY_NOTICE) {
        if (s_notice) {
            s_notice(out->mods);               /* in the reading (UI) task: may draw */
        }
        return false;                          /* not a key: the caller sees a timeout */
    }
    return true;
}

bool pf_kbd_get(pf_key_t *out, TickType_t wait)
{
    /* PF_KEY_REDRAW only reaches screens that ask for it, so it never counts as "any key" */
    return pf_kbd_get_any(out, wait) && out->key != PF_KEY_REDRAW;
}

void pf_kbd_flush(void)
{
    if (s_queue) {
        xQueueReset(s_queue);
    }
}

bool pf_kbd_g0_down(void)
{
    return s_g0;
}

/* the chip as pf_kbd_init leaves it (also after an app had it) */
static void chip_setup(void)
{
    wr(REG_KP_GPIO_1, 0x7F);
    wr(REG_KP_GPIO_2, 0xFF);
    wr(REG_KP_GPIO_3, 0x00);
    uint8_t ev, ec;
    for (int i = 0; i < 32 && rd(REG_KEY_LCK_EC, &ec) == ESP_OK && (ec & 0x0F); i++) {
        rd(REG_KEY_EVENT_A, &ev);
    }
    wr(REG_INT_STAT, 0x03);
    wr(REG_CFG, CFG_KE_IEN);
}

void pf_kbd_app_mode(int mode)
{
    if (mode == s_app_mode) {
        return;
    }
    if (mode == PF_KBD_APP_KEYS && !s_app_queue) {
        s_app_queue = xQueueCreate(32, sizeof(pf_key_t));
        if (!s_app_queue) {
            return;
        }
    }
    int was = s_app_mode;
    s_app_mode = mode;
    if (s_app_queue) {
        xQueueReset(s_app_queue);
    }
    if (was == PF_KBD_APP_RAW && s_dev) {
        s_mods = 0;
        chip_setup();                  /* the app may have changed its registers */
    }
    if (s_task) {
        xTaskNotifyGive(s_task);
    }
}

bool pf_kbd_app_get(pf_key_t *out, TickType_t wait)
{
    return s_app_mode == PF_KBD_APP_KEYS && s_app_queue && xQueueReceive(s_app_queue, out, wait) == pdTRUE;
}
