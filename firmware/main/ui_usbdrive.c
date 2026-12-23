/*
 * USB drive mode: the SD card shows up on the computer as a drive.
 * The Cardputer lets go of the card meanwhile (FAT unmounted, apps and WebIDE
 * can't be opened from this screen). Esc gives the card back.
 */
#include <stdio.h>
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_log.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "nvs.h"
#include "pf_board.h"
#include "pf_usb.h"
#include "icons.h"
#include "ui_priv.h"

static const char *TAG = "usbdrive";

static void drive_draw(const pf_usb_drive_t *d, bool host, bool first, bool tip)
{
    if (first) {
        title("USB drive");
        clear_body();
        ui_btn_t b = {.x = 8, .y = 18, .w = 44, .h = 44, .sel = true, .icon = icon_usb, .isize = 32, .icon_dy = 22};
        ui_buttons_render(16, 48, &b, 1);
        pf_ui_text_aa(60, 22, &pf_font_s, PF_WHITE, C_BG, "SD card = USB drive");
        pf_ui_text_aa(60, 36, &pf_font_s, C_DIM, C_BG, "Open it on the computer");
        hint(" Eject on the computer, then Esc");
    }
    char l[PF_UI_COLS + 1];
    uint16_t c;
    int64_t now = esp_timer_get_time();
    if (d->ejected) {
        snprintf(l, sizeof(l), " Ejected: safe to press Esc");
        c = C_OK;
    } else if (!host) {
        snprintf(l, sizeof(l), " Waiting for a computer...");
        c = C_WARN;
    } else if (d->last_io_us && now - d->last_io_us < 1500000) {
        snprintf(l, sizeof(l), " Computer is reading/writing");
        c = C_INFO;
    } else {
        snprintf(l, sizeof(l), " On the computer");
        c = C_OK;
    }
    pf_ui_line(ROW_FIRST + 5, c, C_BG, l);
    pf_ui_line(ROW_FIRST + 6, C_DIM, C_BG, " Apps and WebIDE are paused");
    if (tip && !host) {
        /* some tablets only see it when it runs on the cable's power */
        pf_ui_line(ROW_FIRST + 7, C_INFO, C_BG, " Not seen? On a tablet, set");
        pf_ui_line(ROW_STATUS, C_INFO, C_BG, " the power switch to OFF");
    } else {
        pf_ui_line(ROW_FIRST + 7, C_FG, C_BG, "");
        pf_ui_line(ROW_STATUS, C_FG, C_BG, "");
    }
}

void usb_drive_screen(void)
{
    if (!ui_ctx()->sd_ok) {
        const char *l[] = {"No SD card", "", "Insert a card and restart"};
        message("USB drive", l, 3, C_WARN);
        return;
    }
    pf_usb_status_t u;
    pf_usb_get_status(&u);
    if (u.mode != PF_USB_NETWORK) {
        /* a one-boot serial start (Reboot to USB serial): a restart brings the drive back */
        if (confirm("USB drive", "USB is serial until a restart", "Restart now?")) {
            nvs_handle_t h;
            if (nvs_open("cide", NVS_READWRITE, &h) == ESP_OK) {
                nvs_set_u8(h, "drive_boot", 1);           /* come back straight here */
                nvs_commit(h);
                nvs_close(h);
            }
            status(C_WARN, "Restarting...");
            vTaskDelay(pdMS_TO_TICKS(300));
            esp_restart();
        }
        return;
    }
    title("USB drive");
    clear_body();
    status(C_WARN, "Handing the card over...");
    sdmmc_card_t *card = pf_board_sd_raw_open();
    if (!card || !pf_usb_drive_start(card)) {
        pf_board_sd_raw_close();
        const char *l[] = {"Could not open the SD card", "for the computer"};
        message("USB drive", l, 2, C_ERR);
        return;
    }
    status(C_DIM, "");
    pf_power_hold(true);
    pf_kbd_flush();
    bool first = true;
    int64_t t0 = esp_timer_get_time();
    while (1) {
        pf_usb_drive_t d;
        pf_usb_drive_status(&d);
        pf_usb_get_status(&u);
        if (u.connected) {
            t0 = esp_timer_get_time();
        }
        drive_draw(&d, u.connected, first, esp_timer_get_time() - t0 > 10000000);
        first = false;
        pf_key_t k;
        if (!pf_kbd_get(&k, pdMS_TO_TICKS(500))) {
            draw_sys_icons(false);
            continue;
        }
        if (!k_back(&k)) {
            continue;
        }
        bool busy = u.connected && !d.ejected;
        if (!busy || confirm("USB drive", "Not ejected on the computer.", "Stop anyway? (copies may break)")) {
            break;
        }
        first = true;
    }
    status(C_WARN, "Taking the card back...");
    pf_usb_drive_stop();
    esp_err_t err = pf_board_sd_raw_close();
    pf_power_hold(false);
    ESP_LOGI(TAG, "card back: %s", esp_err_to_name(err));
    if (err != ESP_OK) {
        const char *l[] = {"The SD card could not be", "mounted again.", "", "Restart the Cardputer"};
        message("USB drive", l, 4, C_ERR);
    }
}
