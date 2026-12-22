#pragma once
/*
 * USB port role.
 *   network : always, normally: a USB network device (CDC-ECM) plus the USB drive (MSC).
 *             Plug the Cardputer into a computer, tablet or phone and it shows up as a
 *             wired network: the Cardputer is 192.168.7.1 (and cardputer-ide.local).
 *   serial  : the chip's USB-Serial-JTAG (esptool, serial log), for one boot only:
 *             pf_usb_reboot_serial_once() (Settings > Reboot to USB serial), or when the
 *             network could not start. Flashing also works any time from the ROM
 *             bootloader: hold G0 while plugging the cable in.
 * Keyboard Mode takes the port over for a while (pf_usb_keyboard_*).
 */
#include <stdbool.h>
#include <stdint.h>
#include "sd_protocol_types.h"
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum { PF_USB_SERIAL = 0, PF_USB_NETWORK = 1 } pf_usb_mode_t;

#define PF_USB_IP "192.168.7.1"

typedef struct {
    pf_usb_mode_t mode;       /* mode running now (serial: a one-boot serial start) */
    bool connected;           /* a USB host is attached (enumerated / SOF seen) */
    bool link_up;             /* network mode: host opened the network interface */
} pf_usb_status_t;

/** Start the USB role chosen in NVS (call after pf_net_start). */
esp_err_t pf_usb_start(void);
void pf_usb_get_status(pf_usb_status_t *out);
/* ---- USB drive mode (not in a serial boot): the SD card as a USB mass-storage drive ---- */
typedef struct {
    bool on;            /* the card is offered to the computer */
    bool ejected;       /* the computer ejected it */
    int64_t last_io_us; /* esp_timer time of the last sector read / write (0 = none) */
    uint32_t transfers;
} pf_usb_drive_t;
/** Offer a raw card (pf_board_sd_raw_open) to the computer. false in a serial boot. */
bool pf_usb_drive_start(sdmmc_card_t *card);
/** Take it away again (waits for a transfer in progress). */
void pf_usb_drive_stop(void);
void pf_usb_drive_status(pf_usb_drive_t *out);

/* ---- keyboard mode: the port is a USB keyboard until _stop (any USB mode) ---- */
esp_err_t pf_usb_keyboard_start(void);
/** A computer has set the keyboard up and can take a key. */
bool pf_usb_keyboard_ready(void);
/** One HID report: modifier bits and one key usage (0 = all keys up). */
bool pf_usb_keyboard_send(uint8_t mods, uint8_t code);
/** Give the port back (network or serial, as it was). */
void pf_usb_keyboard_stop(void);

/** Reboot with the USB port as serial once (esptool, serial log); the next boot is network again. */
void pf_usb_reboot_serial_once(void);

#ifdef __cplusplus
}
#endif
