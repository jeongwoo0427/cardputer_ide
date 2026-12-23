/*
 * Keyboard Mode (home screen): the Cardputer is a keyboard for a computer, phone or
 * tablet, over the USB cable or Bluetooth. Whatever it needs is switched on here and off
 * again on the way out:
 *   USB       the port becomes a plain USB keyboard (pf_usb_keyboard_*); the USB network
 *             or serial port comes back afterwards
 *   Bluetooth NimBLE with a HID service (ui_tools_ble.c); pairing shows a 6-digit code to
 *             type on the computer, and the pairing is kept for next time
 * Every key goes to the computer, Esc included; G0 leaves.
 */
#include <stdio.h>
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "pf_board.h"
#include "pf_usb.h"
#include "esp_timer.h"
#include "ui_priv.h"
#include "ui_tools.h"

/* key -> HID usage + modifier bits (US layout) */
static bool hid_code(const pf_key_t *k, uint8_t *code, uint8_t *mod)
{
    static const char SHIFTED[] = "!@#$%^&*()";
    int c = k->key;
    *mod = 0;
    if (k->mods & PF_MOD_CTRL) {
        *mod |= 0x01;
    }
    if (k->mods & PF_MOD_ALT) {
        *mod |= 0x04;
    }
    if (k->mods & PF_MOD_OPT) {
        *mod |= 0x08;                                  /* GUI: cmd / win */
    }
    if (c >= 'a' && c <= 'z') {
        *code = 0x04 + (c - 'a');
    } else if (c >= 'A' && c <= 'Z') {
        *code = 0x04 + (c - 'A');
        *mod |= 0x02;
    } else if (c >= '1' && c <= '9') {
        *code = 0x1E + (c - '1');
    } else if (c == '0') {
        *code = 0x27;
    } else if (c && strchr(SHIFTED, c)) {
        *code = c == ')' ? 0x27 : 0x1E + (int)(strchr(SHIFTED, c) - SHIFTED);
        *mod |= 0x02;
    } else {
        static const char PLAIN[] = "-=[]\\;'`,./";
        static const char SHIFT[] = "_+{}|:\"~<>?";
        static const uint8_t CODES[] = {0x2D, 0x2E, 0x2F, 0x30, 0x31, 0x33, 0x34, 0x35, 0x36, 0x37, 0x38};
        const char *p = c ? strchr(PLAIN, c) : NULL;
        const char *q = c ? strchr(SHIFT, c) : NULL;
        if (c == ' ') {
            *code = 0x2C;
        } else if (p) {
            *code = CODES[p - PLAIN];
        } else if (q) {
            *code = CODES[q - SHIFT];
            *mod |= 0x02;
        } else {
            switch (c) {
            case PF_KEY_ENTER: *code = 0x28; break;
            case PF_KEY_ESC: *code = 0x29; break;
            case PF_KEY_BACKSPACE: *code = 0x2A; break;
            case PF_KEY_TAB: *code = 0x2B; break;
            case PF_KEY_DELETE: *code = 0x4C; break;
            case PF_KEY_RIGHT: *code = 0x4F; break;
            case PF_KEY_LEFT: *code = 0x50; break;
            case PF_KEY_DOWN: *code = 0x51; break;
            case PF_KEY_UP: *code = 0x52; break;
            default:
                if (c >= PF_KEY_F1 && c <= PF_KEY_F1 + 11) {
                    *code = 0x3A + (c - PF_KEY_F1);
                } else {
                    return false;
                }
            }
        }
    }
    return true;
}

enum { VIA_USB, VIA_BT };

/* 0 waiting, 1 pairing, 2 ready */
static int link_state(int via, uint32_t *passkey)
{
    *passkey = 0;
    if (via == VIA_USB) {
        return pf_usb_keyboard_ready() ? 2 : 0;
    }
    return ui_ble_kbd_state(passkey);
}

static bool send_key(int via, uint8_t mod, uint8_t code)
{
    return via == VIA_USB ? pf_usb_keyboard_send(mod, code) : ui_ble_kbd_send(mod, code);
}

static void draw_state(int via, int state, uint32_t passkey, bool was_network)
{
    clear_body();
    if (state == 2) {
        pf_ui_line(ROW_FIRST, C_OK, C_BG, via == VIA_USB ? " Connected (USB): type away" : " Connected (Bluetooth)");
        pf_ui_line(ROW_FIRST + 2, C_DIM, C_BG, " fn + ; , . /   arrows");
        pf_ui_line(ROW_FIRST + 3, C_DIM, C_BG, " fn + `   Esc    fn + 1..=  F1..");
        pf_ui_line(ROW_FIRST + 4, C_DIM, C_BG, " opt = cmd / win key");
        return;
    }
    if (via == VIA_USB) {
        pf_ui_line(ROW_FIRST, C_WARN, C_BG, " Waiting for a computer...");
        pf_ui_line(ROW_FIRST + 2, C_FG, C_BG, " Plug the USB-C cable into");
        pf_ui_line(ROW_FIRST + 3, C_FG, C_BG, " a computer, phone or tablet");
        if (was_network) {
            pf_ui_line(ROW_FIRST + 5, C_DIM, C_BG, " USB network is off in here");
        }
        return;
    }
    if (state == 1 && passkey) {
        pf_ui_line(ROW_FIRST, C_WARN, C_BG, " Type this code on the");
        pf_ui_line(ROW_FIRST + 1, C_WARN, C_BG, " computer to pair:");
        char code[8];
        snprintf(code, sizeof(code), "%06lu", (unsigned long)passkey);
        pf_ui_text_center(ROW_FIRST * PF_UI_ROW_H + 34, &pf_font_l, PF_WHITE, C_BG, code);
        return;
    }
    if (state == 1) {
        pf_ui_line(ROW_FIRST, C_WARN, C_BG, " Connecting...");
        return;
    }
    pf_ui_line(ROW_FIRST, C_WARN, C_BG, " Waiting for a computer...");
    pf_ui_line(ROW_FIRST + 2, C_FG, C_BG, " On the computer or phone:");
    pf_ui_line(ROW_FIRST + 3, C_FG, C_BG, " Bluetooth > add device >");
    pf_ui_line(ROW_FIRST + 4, C_INFO, C_BG, "   CardputerIDE KB");
    pf_ui_line(ROW_FIRST + 6, C_DIM, C_BG, " Paired before? It reconnects");
}

static void run(int via)
{
    pf_usb_status_t usb;
    pf_usb_get_status(&usb);
    bool was_network = usb.mode == PF_USB_NETWORK;
    title("Keyboard Mode");
    clear_body();
    if (via == VIA_USB) {
        status(C_WARN, "Starting USB keyboard...");
        if (pf_usb_keyboard_start() != ESP_OK) {
            const char *l[] = {"The USB keyboard did not", "start"};
            message("Keyboard Mode", l, 2, C_ERR);
            return;
        }
        status(C_DIM, "");
    } else if (!ui_ble_kbd_open()) {
        return;
    }
    pf_power_hold(true);
    pf_kbd_keyboard_mode(true);                        /* Opt+[ ] is the computer's, not brightness */
    title(via == VIA_USB ? "Keyboard Mode: USB" : "Keyboard Mode: Bluetooth");
    hint(" Keys go to the computer  G0: quit");
    pf_kbd_flush();
    int shown = -1, typed = 0;
    uint32_t shown_key = 0;
    int64_t wait_since = esp_timer_get_time();
    bool tip = false;
    while (1) {
        uint32_t passkey;
        int state = link_state(via, &passkey);
        if (state != shown || passkey != shown_key) {
            shown = state;
            shown_key = passkey;
            draw_state(via, state, passkey, was_network);
            wait_since = esp_timer_get_time();
            tip = false;
        }
        if (via == VIA_USB && state == 0 && !tip && esp_timer_get_time() - wait_since > 10000000) {
            /* some tablets only see it when it runs on the cable's power */
            tip = true;
            pf_ui_line(ROW_FIRST + 6, C_INFO, C_BG, " Not seen? On a tablet, set");
            pf_ui_line(ROW_FIRST + 7, C_INFO, C_BG, " the power switch to OFF");
        }
        pf_key_t k;
        if (!pf_kbd_get(&k, pdMS_TO_TICKS(200))) {
            draw_sys_icons(false);
            continue;
        }
        if (k.key == PF_KEY_G0) {
            break;
        }
        uint8_t code, mod;
        if (state == 2 && hid_code(&k, &code, &mod)) {
            send_key(via, mod, code);
            vTaskDelay(pdMS_TO_TICKS(8));
            send_key(via, 0, 0);                       /* release */
            char l[PF_UI_COLS + 1];
            snprintf(l, sizeof(l), " Keys sent: %d", ++typed);
            status(C_DIM, l);
        }
    }
    if (via == VIA_USB) {
        status(C_WARN, was_network ? "USB network coming back..." : "USB serial coming back...");
        pf_usb_keyboard_stop();
    } else {
        ui_ble_kbd_close();
    }
    pf_kbd_keyboard_mode(false);
    pf_power_hold(false);
}

void keyboard_mode_screen(void)
{
    static int sel;
    while (1) {
        const char *items[] = {"USB cable", "Bluetooth", "\x02", "Forget Bluetooth pairings"};
        int pick = list_menu("Keyboard Mode", items, 4, &sel, " Enter: start  Esc: back", NULL);
        if (pick < 0) {
            return;
        }
        if (pick == 0) {
            run(VIA_USB);
        } else if (pick == 1) {
            run(VIA_BT);
        } else if (pick == 3 && confirm("Bluetooth", "Forget every computer", "paired with the keyboard?")) {
            bool ok = ui_ble_forget_all();
            const char *l[] = {ok ? "Pairings forgotten" : "Could not start Bluetooth", "",
                               ok ? "Remove \"CardputerIDE KB\" on" : "Not enough memory?",
                               ok ? "the computer too, then pair" : ""};
            message("Bluetooth", l, ok ? 4 : 3, ok ? C_OK : C_ERR);
        }
    }
}
