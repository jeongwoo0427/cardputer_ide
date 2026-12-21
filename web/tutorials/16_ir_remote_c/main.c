/*
 * Tutorial 16 - IR remote control: send and receive (C)
 *
 * What you learn
 *   - how IR remotes talk: a 38 kHz blinking LED, switched on and off in a pattern
 *   - the NEC protocol: a 9 ms header, then address and command bytes (each followed by its
 *     inverse, so errors show), sent as short / long gaps
 *   - sending from the Cardputer's IR LED (G44) and decoding with a receiver module
 *
 * Sending needs nothing extra: point the top of the Cardputer at the device. Many TVs,
 * LED strips and fans with cheap remotes use NEC; find your remote's codes by receiving
 * them first.
 * Receiving needs an IR receiver module (VS1838B, TSOP38238, M5Stack IR unit): OUT to G1,
 * VCC to 3.3V or 5V, GND to GND. Without one, the lesson still sends.
 *
 * Keys: 0-9 send command 0-9 to ADDRESS, Enter ends. Codes the receiver catches (from any
 * remote, or the Cardputer's own LED bouncing off a wall) are shown; press Space to send
 * the last code caught - a tiny learning remote.
 *
 * Same lesson in Python: tutorials/16_ir_remote_py
 */
#include <stdio.h>
#include "bsp/esp-bsp.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "ir_remote.h"

#define RX_PIN  1
#define ADDRESS 0x00
#define BG 0x0000
#define FG 0xFFFF
#define HI 0xFC60

int main(void)
{
    esp_lcd_panel_handle_t panel;
    ESP_ERROR_CHECK(bsp_display_new(NULL, &panel, NULL));
    bsp_display_fill_rect(0, 0, BSP_LCD_H_RES, BSP_LCD_V_RES, BG);
    bsp_display_text(4, 4, "IR remote", FG, BG, 1);
    bsp_display_text(4, 30, "0-9 send, Space resend, Enter end", FG, BG, 0);

    bool rx = ir_receiver_start(RX_PIN) == ESP_OK;
    bsp_display_text(4, 46, rx ? "receiver on G1" : "no receiver", FG, BG, 0);

    uint16_t last_addr = ADDRESS;
    uint8_t last_cmd = 0;
    bool have_last = false;
    char line[40];
    while (1) {
        bsp_key_event_t ev;
        if (bsp_keyboard_read(&ev, 0) == ESP_OK && ev.pressed) {
            if (ev.key == BSP_KEY_ENTER) {
                break;
            }
            if ((ev.key >= '0' && ev.key <= '9') || (ev.key == ' ' && have_last)) {
                uint16_t a = ev.key == ' ' ? last_addr : ADDRESS;
                uint8_t c = ev.key == ' ' ? last_cmd : (uint8_t)(ev.key - '0');
                esp_err_t err = ir_send_nec(a, c);
                snprintf(line, sizeof line, "sent  %04X %02X %s   ", a, c, err == ESP_OK ? "" : "failed");
                bsp_display_text(4, 70, line, HI, BG, 1);
            }
        }
        if (rx) {
            uint16_t addr;
            uint8_t cmd;
            /* waits up to 50 ms: also the loop's pace */
            if (ir_receive_nec(&addr, &cmd, 50) == 1) {
                snprintf(line, sizeof line, "got   %04X %02X   ", addr, cmd);
                bsp_display_text(4, 100, line, FG, BG, 1);
                printf("NEC address 0x%04X command 0x%02X\n", addr, cmd);
                last_addr = addr, last_cmd = cmd, have_last = true;
            }
        } else {
            vTaskDelay(pdMS_TO_TICKS(50));
        }
    }
    return 0;
}
