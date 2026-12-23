/* CardputerIDE SDK — board support for the M5Stack Cardputer ADV, in the style of
 * Espressif's esp-bsp components (#include "bsp/esp-bsp.h", bsp_display_new(),
 * bsp_i2c_get_handle(), bsp_audio_codec_speaker_init(), ...). These functions hand
 * you the board's peripherals; from there you use the ESP-IDF drivers themselves
 * (esp_lcd, i2c_master, ledc, esp_adc, esp_codec_dev).
 *
 * Functions marked "CardputerIDE" are not in esp-bsp: real projects would use a
 * graphics library (LVGL) for text and shapes, and write their own keyboard driver. */
#pragma once
#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"
#include "driver/gpio.h"
#include "driver/i2c_master.h"
#include "esp_lcd_types.h"
#include "esp_codec_dev.h"

/* ---- pins ---- */
#define BSP_I2C_SDA          GPIO_NUM_8    /*!< internal bus */
#define BSP_I2C_SCL          GPIO_NUM_9
#define BSP_GROVE_SDA        GPIO_NUM_2    /*!< Grove port (G2) */
#define BSP_GROVE_SCL        GPIO_NUM_1    /*!< Grove port (G1) */
#define BSP_LCD_BACKLIGHT    GPIO_NUM_38   /*!< also lights the RGB LED */
#define BSP_BUTTON_G0        GPIO_NUM_0    /*!< the side button (0 when pressed); pressing it stops the app */
#define BSP_IR_TX            GPIO_NUM_44   /*!< infrared LED */
#define BSP_BATTERY_ADC_CH   9             /*!< ADC1 channel 9 = GPIO10, battery / 2 */
#define BSP_KEYBOARD_ADDR    0x34          /*!< TCA8418 keypad scanner */
#define BSP_CODEC_ADDR       0x18          /*!< ES8311 audio codec */
#define BSP_IMU_ADDR         0x69          /*!< BMI270 motion sensor */

/* ---- display: ST7789, 240 x 135, RGB565 ---- */
#define BSP_LCD_H_RES        240
#define BSP_LCD_V_RES        135
/** Colour from 8-bit red, green, blue, as a plain RGB565 value. */
#define BSP_RGB565(r, g, b)  ((uint16_t)((((r) & 0xF8) << 8) | (((g) & 0xFC) << 3) | ((b) >> 3)))
/** RGB565 with its bytes swapped: what esp_lcd_panel_draw_bitmap() sends to the panel. */
#define BSP_RGB565_SWAP(c)   ((uint16_t)(((c) >> 8) | ((c) << 8)))

typedef struct {
    int max_transfer_sz;              /*!< 0 = default */
} bsp_display_config_t;

/** The display, ready to draw on (esp_lcd_panel_draw_bitmap). ret_io may be NULL. */
esp_err_t bsp_display_new(const bsp_display_config_t *config, esp_lcd_panel_handle_t *ret_panel,
                          esp_lcd_panel_io_handle_t *ret_io);
/** Backlight brightness 0-100 % (0 = off). */
esp_err_t bsp_display_brightness_set(int brightness_percent);
/** Backlight on at the user's brightness. */
esp_err_t bsp_display_backlight_on(void);
/** Backlight off. */
esp_err_t bsp_display_backlight_off(void);

/** CardputerIDE: fill a rectangle with a plain RGB565 colour (BSP_RGB565). */
esp_err_t bsp_display_fill_rect(int x, int y, int w, int h, uint16_t color);
/** CardputerIDE: text with the firmware's fonts. font 0 = small (7 x 12 px a character),
 *  1 = large (12 x 20). Colours are plain RGB565. */
esp_err_t bsp_display_text(int x, int y, const char *text, uint16_t fg, uint16_t bg, int font);

/* ---- I2C ---- */
/** Start the internal I2C bus (already running: returns ESP_OK). */
esp_err_t bsp_i2c_init(void);
/** The internal bus: keyboard 0x34, codec 0x18, motion sensor 0x69. */
i2c_master_bus_handle_t bsp_i2c_get_handle(void);

/* ---- keyboard ---- */
/** Key codes in bsp_key_event_t.key beside ASCII characters. */
#define BSP_KEY_BACKSPACE 0x08
#define BSP_KEY_TAB       0x09
#define BSP_KEY_ENTER     0x0A
#define BSP_KEY_ESC       0x1B
#define BSP_KEY_DELETE    0x7F
#define BSP_KEY_UP        0x100       /*!< Fn + ; */
#define BSP_KEY_DOWN      0x101       /*!< Fn + . */
#define BSP_KEY_LEFT      0x102       /*!< Fn + , */
#define BSP_KEY_RIGHT     0x103       /*!< Fn + / */
#define BSP_KEY_F1        0x110       /*!< Fn + 1 .. Fn + = are F1 .. F12 */
#define BSP_KEY_MOD_SHIFT 0x01
#define BSP_KEY_MOD_FN    0x02
#define BSP_KEY_MOD_CTRL  0x04
#define BSP_KEY_MOD_ALT   0x08
#define BSP_KEY_MOD_OPT   0x10

typedef struct {
    uint16_t key;                     /*!< ASCII or BSP_KEY_*; 0 for a modifier key */
    uint8_t mods;                     /*!< BSP_KEY_MOD_* held */
    uint8_t row;                      /*!< 0-3 on the printed keyboard */
    uint8_t col;                      /*!< 0-13 */
    bool pressed;                     /*!< true = went down, false = came up */
} bsp_key_event_t;

/** CardputerIDE: the next key event, waiting up to timeout_ms (0 = don't wait).
 *  ESP_ERR_TIMEOUT if none. Esc never arrives: Esc (and G0) stop the app. */
esp_err_t bsp_keyboard_read(bsp_key_event_t *event, uint32_t timeout_ms);
/** CardputerIDE: hand the keyboard chip (TCA8418, 0x34 on bsp_i2c_get_handle()) to the
 *  app, to read its key events over I2C yourself. bsp_keyboard_read() stops working. */
esp_err_t bsp_keyboard_init(void);

/* ---- audio ---- */
/** The speaker (ES8311 DAC). Open it with esp_codec_dev_open(). */
esp_codec_dev_handle_t bsp_audio_codec_speaker_init(void);
/** The microphone (ES8311 ADC). Open it with esp_codec_dev_open(). */
esp_codec_dev_handle_t bsp_audio_codec_microphone_init(void);
/** CardputerIDE: the user's speaker volume, 0-100 in steps of 10 (0 = muted). Read only:
 *  the user sets it with Fn+[ / Fn+] or Settings > Volume. */
int bsp_audio_volume(void);

/* ---- motion sensor ---- */
/** CardputerIDE: load the BMI270's config and start it (accel +-8 g at 100 Hz, gyro
 *  +-2000 dps at 200 Hz). Then read its registers at BSP_IMU_ADDR over I2C. */
esp_err_t bsp_imu_init(void);
