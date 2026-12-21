/*
 * USB network device (CDC-ECM via TinyUSB) with its own lwIP interface and a
 * DHCP server, so the HTTP API / web IDE / mDNS work over a cable.
 *
 * Keyboard mode (pf_usb_keyboard_start / _stop) takes the port over for a while: the
 * network (or the chip's USB-Serial-JTAG in serial mode) goes away, TinyUSB comes up as a
 * plain HID keyboard, and the port goes back to what it was afterwards.
 */
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "esp_log.h"
#include "esp_mac.h"
#include "esp_netif.h"
#include "esp_system.h"
#include "nvs.h"
#include "driver/usb_serial_jtag.h"
#include "hal/usb_serial_jtag_ll.h"
#include "esp_timer.h"
#include "sdmmc_cmd.h"
#include "tinyusb.h"
#include "tinyusb_default_config.h"
#include "tusb.h"
#include "device/usbd_pvt.h"
#include "pf_board.h"
#include "pf_net.h"
#include "pf_usb.h"

static const char *TAG = "pf_usb";
#define NVS_NS "cide"

static pf_usb_mode_t s_mode, s_saved;
static volatile bool s_keyboard;          /* keyboard mode has the port */
static bool s_net_ready;                  /* the lwIP side exists (made once) */
static esp_netif_t *s_netif;
static volatile bool s_link;

static int nvs_get(const char *key, int def)
{
    nvs_handle_t h;
    int8_t v = def;
    if (nvs_open(NVS_NS, NVS_READONLY, &h) == ESP_OK) {
        nvs_get_i8(h, key, &v);
        nvs_close(h);
    }
    return v;
}

static void nvs_set(const char *key, int v)
{
    nvs_handle_t h;
    if (nvs_open(NVS_NS, NVS_READWRITE, &h) == ESP_OK) {
        nvs_set_i8(h, key, (int8_t)v);
        nvs_commit(h);
        nvs_close(h);
    }
}

/* ---- USB descriptors: a CDC-ECM network (macOS, iPadOS, Linux, Android use it
 * without drivers; the esp_tinyusb defaults only cover NCM, which macOS ignored)
 * plus a mass-storage drive that has no medium until USB drive mode puts the SD
 * card in it ---- */

enum { ITF_NET = 0, ITF_NET_DATA, ITF_MSC, ITF_TOTAL };
enum { STR_LANG = 0, STR_MANUF, STR_PRODUCT, STR_SERIAL, STR_NET, STR_MAC, STR_MSC, STR_COUNT };
#define EP_NOTIF   0x81
#define EP_OUT     0x02
#define EP_IN      0x82
#define EP_MSC_OUT 0x03
#define EP_MSC_IN  0x83

static const uint8_t s_cfg_desc[] = {
    TUD_CONFIG_DESCRIPTOR(1, ITF_TOTAL, 0, TUD_CONFIG_DESC_LEN + TUD_CDC_ECM_DESC_LEN + TUD_MSC_DESC_LEN, 0, 100),
    TUD_CDC_ECM_DESCRIPTOR(ITF_NET, STR_NET, STR_MAC, EP_NOTIF, 64, EP_OUT, EP_IN, 64, CFG_TUD_NET_MTU),
    TUD_MSC_DESCRIPTOR(ITF_MSC, STR_MSC, EP_MSC_OUT, EP_MSC_IN, 64),
};
/* our own device descriptors, so turning HID on in TinyUSB doesn't change the network's
 * product id (a new id makes computers set the network up again) */
static const tusb_desc_device_t s_dev_net = {
    .bLength = sizeof(tusb_desc_device_t), .bDescriptorType = TUSB_DESC_DEVICE, .bcdUSB = 0x0200,
    .bDeviceClass = TUSB_CLASS_MISC, .bDeviceSubClass = MISC_SUBCLASS_COMMON, .bDeviceProtocol = MISC_PROTOCOL_IAD,
    .bMaxPacketSize0 = CFG_TUD_ENDPOINT0_SIZE, .idVendor = 0x303A, .idProduct = 0x4002, .bcdDevice = 0x0100,
    .iManufacturer = STR_MANUF, .iProduct = STR_PRODUCT, .iSerialNumber = STR_SERIAL, .bNumConfigurations = 1,
};
static const tusb_desc_device_t s_dev_kbd = {
    .bLength = sizeof(tusb_desc_device_t), .bDescriptorType = TUSB_DESC_DEVICE, .bcdUSB = 0x0200,
    .bDeviceClass = 0, .bDeviceSubClass = 0, .bDeviceProtocol = 0,
    .bMaxPacketSize0 = CFG_TUD_ENDPOINT0_SIZE, .idVendor = 0x303A, .idProduct = 0x4004, .bcdDevice = 0x0100,
    .iManufacturer = STR_MANUF, .iProduct = STR_PRODUCT, .iSerialNumber = STR_SERIAL, .bNumConfigurations = 1,
};

/* keyboard mode: one boot-protocol keyboard */
static const uint8_t s_kbd_report[] = {TUD_HID_REPORT_DESC_KEYBOARD()};
#define EP_KBD 0x81
static const uint8_t s_kbd_cfg_desc[] = {
    TUD_CONFIG_DESCRIPTOR(1, 1, 0, TUD_CONFIG_DESC_LEN + TUD_HID_DESC_LEN, TUSB_DESC_CONFIG_ATT_REMOTE_WAKEUP, 100),
    TUD_HID_DESCRIPTOR(0, 0, HID_ITF_PROTOCOL_KEYBOARD, sizeof(s_kbd_report), EP_KBD, 8, 10),
};
static char s_serial[13], s_mac_str[13];
static const char *s_strings[STR_COUNT] = {
    (const char[]){0x09, 0x04}, "M5Stack", "CardputerIDE", s_serial, "CardputerIDE network", s_mac_str,
    "CardputerIDE SD card",
};

/* ---- USB drive (MSC): sectors of the raw SD card, only in USB drive mode ---- */

static sdmmc_card_t *volatile s_drive;    /* NULL: no medium */
static SemaphoreHandle_t s_drive_mu;
static volatile bool s_drive_attention;   /* tell the host the medium changed */
static volatile bool s_drive_ejected;
static volatile int64_t s_drive_io;       /* last read / write */
static volatile uint32_t s_drive_rw;

/* esp_tinyusb calls these on (un)mount when MSC is on; its own storage code is not used */
void msc_storage_mount_to_usb(void) {}
void msc_storage_mount_to_app(void) {}

void tud_msc_inquiry_cb(uint8_t lun, uint8_t vendor_id[8], uint8_t product_id[16], uint8_t product_rev[4])
{
    memcpy(vendor_id, "M5Stack ", 8);
    memcpy(product_id, "CardputerIDE SD ", 16);
    memcpy(product_rev, "1.0 ", 4);
}

bool tud_msc_test_unit_ready_cb(uint8_t lun)
{
    if (!s_drive || s_drive_ejected) {
        tud_msc_set_sense(lun, SCSI_SENSE_NOT_READY, 0x3A, 0x00);        /* medium not present */
        return false;
    }
    if (s_drive_attention) {
        s_drive_attention = false;
        tud_msc_set_sense(lun, SCSI_SENSE_UNIT_ATTENTION, 0x28, 0x00);   /* medium may have changed */
        return false;
    }
    return true;
}

void tud_msc_capacity_cb(uint8_t lun, uint32_t *block_count, uint16_t *block_size)
{
    sdmmc_card_t *c = s_drive;
    *block_count = c ? (uint32_t)c->csd.capacity : 0;
    *block_size = c ? (uint16_t)c->csd.sector_size : 512;
}

bool tud_msc_start_stop_cb(uint8_t lun, uint8_t power_condition, bool start, bool load_eject)
{
    if (load_eject && !start) {
        s_drive_ejected = true;                  /* ejected on the computer */
        ESP_LOGI(TAG, "USB drive ejected by the host");
    }
    return true;
}

bool tud_msc_is_writable_cb(uint8_t lun) { return s_drive != NULL; }

int32_t tud_msc_read10_cb(uint8_t lun, uint32_t lba, uint32_t offset, void *buffer, uint32_t bufsize)
{
    int32_t r = -1;
    xSemaphoreTake(s_drive_mu, portMAX_DELAY);
    sdmmc_card_t *c = s_drive;
    if (c && offset == 0 && bufsize % 512 == 0 &&
        sdmmc_read_sectors(c, buffer, lba, bufsize / 512) == ESP_OK) {
        r = (int32_t)bufsize;
    }
    xSemaphoreGive(s_drive_mu);
    s_drive_io = esp_timer_get_time();
    s_drive_rw++;
    return r;
}

int32_t tud_msc_write10_cb(uint8_t lun, uint32_t lba, uint32_t offset, uint8_t *buffer, uint32_t bufsize)
{
    int32_t r = -1;
    xSemaphoreTake(s_drive_mu, portMAX_DELAY);
    sdmmc_card_t *c = s_drive;
    if (c && offset == 0 && bufsize % 512 == 0 &&
        sdmmc_write_sectors(c, buffer, lba, bufsize / 512) == ESP_OK) {
        r = (int32_t)bufsize;
    }
    xSemaphoreGive(s_drive_mu);
    s_drive_io = esp_timer_get_time();
    s_drive_rw++;
    return r;
}

int32_t tud_msc_scsi_cb(uint8_t lun, uint8_t const scsi_cmd[16], void *buffer, uint16_t bufsize)
{
    switch (scsi_cmd[0]) {
    case 0x1E:                                   /* PREVENT ALLOW MEDIUM REMOVAL */
        return 0;
    default:
        tud_msc_set_sense(lun, SCSI_SENSE_ILLEGAL_REQUEST, 0x20, 0x00);
        return -1;
    }
}

bool pf_usb_drive_start(sdmmc_card_t *card)
{
    if (s_mode != PF_USB_NETWORK || !card) {
        return false;
    }
    if (!s_drive_mu) {
        s_drive_mu = xSemaphoreCreateMutex();
    }
    s_drive_ejected = false;
    s_drive_rw = 0;
    s_drive_io = 0;
    s_drive = card;
    s_drive_attention = true;
    ESP_LOGI(TAG, "USB drive on");
    return true;
}

void pf_usb_drive_stop(void)
{
    if (!s_drive_mu) {
        return;
    }
    xSemaphoreTake(s_drive_mu, portMAX_DELAY);   /* waits for a sector transfer in progress */
    s_drive = NULL;
    xSemaphoreGive(s_drive_mu);
    ESP_LOGI(TAG, "USB drive off");
}

void pf_usb_drive_status(pf_usb_drive_t *out)
{
    out->on = s_drive != NULL;
    out->ejected = s_drive_ejected;
    out->last_io_us = s_drive_io;
    out->transfers = s_drive_rw;
}

/* host-side MAC (TinyUSB's RNDIS code also wants this symbol) */
uint8_t tud_network_mac_address[6];

/* ---- lwIP side ---- */

typedef struct {
    uint16_t len;
    uint8_t data[];
} pkt_t;

/* Outgoing frames wait here: only one USB transfer can be in flight, and a frame
 * dropped while the endpoint is busy costs a TCP retransmit timeout (seconds). */
#define TXQ_LEN 16
static QueueHandle_t s_txq;
static volatile bool s_pump_pending;

/* TinyUSB task only (the only place that may call tud_network_*): send the next frame if the endpoint is free */
static void pump(void)
{
    pkt_t *p;
    while (tud_network_can_xmit(0) && xQueueReceive(s_txq, &p, 0) == pdTRUE) {
        tud_network_xmit(p, p->len);          /* copies through tud_network_xmit_cb */
        free(p);
    }
}

static void do_pump(void *arg)
{
    (void)arg;
    s_pump_pending = false;
    pump();
}

/* Wraps TinyUSB's ECM transfer callback (-Wl,--wrap=netd_xfer_cb): when the IN transfer
 * finishes, the next queued frame goes out right away. */
bool __real_netd_xfer_cb(uint8_t rhport, uint8_t ep_addr, xfer_result_t result, uint32_t xferred_bytes);
bool __wrap_netd_xfer_cb(uint8_t rhport, uint8_t ep_addr, xfer_result_t result, uint32_t xferred_bytes)
{
    bool r = __real_netd_xfer_cb(rhport, ep_addr, result, xferred_bytes);
    if (s_txq) {
        pump();
    }
    return r;
}

static void txq_flush(void)
{
    pkt_t *p;
    while (s_txq && xQueueReceive(s_txq, &p, 0) == pdTRUE) {
        free(p);
    }
}

static esp_err_t netif_tx(void *h, void *buffer, size_t len)
{
    (void)h;
    if (!s_link || !tud_mounted() || len > CFG_TUD_NET_MTU + 14) {
        return ESP_OK;          /* drop quietly while the host is away */
    }
    pkt_t *p = malloc(sizeof(pkt_t) + len);
    if (!p) {
        return ESP_ERR_NO_MEM;
    }
    p->len = (uint16_t)len;
    memcpy(p->data, buffer, len);
    if (xQueueSend(s_txq, &p, pdMS_TO_TICKS(50)) != pdTRUE) {
        free(p);                /* host stopped reading */
        return ESP_OK;
    }
    if (!s_pump_pending) {
        s_pump_pending = true;
        usbd_defer_func(do_pump, NULL, false);
    }
    return ESP_OK;
}

static void netif_free_rx(void *h, void *buffer)
{
    (void)h;
    free(buffer);
}

/* ---- TinyUSB network class callbacks ---- */

bool tud_network_recv_cb(const uint8_t *src, uint16_t size)
{
    if (s_netif && size) {
        void *copy = malloc(size);
        if (copy) {
            memcpy(copy, src, size);
            esp_netif_receive(s_netif, copy, size, copy);
        }
    }
    tud_network_recv_renew();
    return true;
}

uint16_t tud_network_xmit_cb(uint8_t *dst, void *ref, uint16_t arg)
{
    const pkt_t *p = ref;
    memcpy(dst, p->data, p->len);
    return p->len;
}

void tud_network_init_cb(void)
{
    s_link = true;              /* host (re)opened the interface */
}

/* ---- TinyUSB HID class callbacks (keyboard mode) ---- */

uint8_t const *tud_hid_descriptor_report_cb(uint8_t instance)
{
    (void)instance;
    return s_kbd_report;
}

uint16_t tud_hid_get_report_cb(uint8_t instance, uint8_t report_id, hid_report_type_t type, uint8_t *buf, uint16_t len)
{
    return 0;
}

void tud_hid_set_report_cb(uint8_t instance, uint8_t report_id, hid_report_type_t type, uint8_t const *buf, uint16_t len)
{
    /* Caps Lock etc. LEDs from the computer: nothing to show them on */
}

static bool probe_tinyusb(void) { return tud_mounted(); }
static bool probe_jtag(void) { return usb_serial_jtag_is_connected(); }

/* every 500 ms on pf_board's shared power task: the host plugged in or out */
static bool s_was_mounted;
static void watch_usb(void)
{
    if (s_keyboard) {
        return;
    }
    bool m = tud_mounted();
    if (m != s_was_mounted) {
        s_was_mounted = m;
        s_link = m;
        ESP_LOGI(TAG, "USB host %s", m ? "attached" : "detached");
        if (m) {
            esp_netif_action_connected(s_netif, NULL, 0, NULL);
            pf_net_interface_up(s_netif);   /* answer cardputer-ide.local on the cable */
        } else {
            esp_netif_action_disconnected(s_netif, NULL, 0, NULL);
            txq_flush();
        }
    }
}

static esp_err_t install_net_usb(void)
{
    tinyusb_config_t tcfg = TINYUSB_DEFAULT_CONFIG();
    tcfg.descriptor.device = &s_dev_net;
    tcfg.descriptor.full_speed_config = s_cfg_desc;
    tcfg.descriptor.string = s_strings;
    tcfg.descriptor.string_count = STR_COUNT;
    esp_err_t err = tinyusb_driver_install(&tcfg);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "tinyusb: %s", esp_err_to_name(err));
    }
    return err;
}

static esp_err_t start_network(void)
{
    uint8_t mac[6];
    esp_read_mac(mac, ESP_MAC_ETH);
    snprintf(s_serial, sizeof(s_serial), "%02X%02X%02X%02X%02X%02X", mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
    /* host side MAC: locally administered, differs from ours */
    memcpy(tud_network_mac_address, mac, 6);
    tud_network_mac_address[0] |= 0x02;
    tud_network_mac_address[5] ^= 0x01;
    const uint8_t *hm = tud_network_mac_address;
    snprintf(s_mac_str, sizeof(s_mac_str), "%02X%02X%02X%02X%02X%02X", hm[0], hm[1], hm[2], hm[3], hm[4], hm[5]);

    s_txq = xQueueCreate(TXQ_LEN, sizeof(pkt_t *));
    if (!s_txq) {
        return ESP_ERR_NO_MEM;
    }
    esp_err_t err = install_net_usb();
    if (err != ESP_OK) {
        return err;
    }


    esp_netif_ip_info_t ip = {0};
    esp_netif_str_to_ip4(PF_USB_IP, &ip.ip);
    esp_netif_str_to_ip4(PF_USB_IP, &ip.gw);
    esp_netif_str_to_ip4("255.255.255.0", &ip.netmask);
    esp_netif_inherent_config_t base = {
        .flags = ESP_NETIF_DHCP_SERVER | ESP_NETIF_FLAG_AUTOUP,
        .ip_info = &ip,
        .if_key = "USB_NCM",
        .if_desc = "usb",
        .route_prio = 5,
    };
    esp_netif_driver_ifconfig_t drv = {
        .handle = (void *)1,
        .transmit = netif_tx,
        .driver_free_rx_buffer = netif_free_rx,
    };
    esp_netif_config_t cfg = {.base = &base, .driver = &drv, .stack = ESP_NETIF_NETSTACK_DEFAULT_ETH};
    s_netif = esp_netif_new(&cfg);
    if (!s_netif) {
        return ESP_FAIL;
    }
    esp_netif_set_mac(s_netif, mac);
    /* never offer ourselves as the router: the host keeps its internet route */
    esp_netif_dhcps_stop(s_netif);
    uint8_t offer = 0;
    esp_netif_dhcps_option(s_netif, ESP_NETIF_OP_SET, ESP_NETIF_ROUTER_SOLICITATION_ADDRESS, &offer, sizeof(offer));
    esp_netif_action_start(s_netif, NULL, 0, NULL);
    esp_netif_dhcps_start(s_netif);

    pf_net_add_interface(s_netif);
    pf_board_set_usb_probe(probe_tinyusb);
    pf_board_add_poll(watch_usb, 500);
    s_net_ready = true;
    ESP_LOGI(TAG, "USB network: Cardputer is %s on the cable", PF_USB_IP);
    return ESP_OK;
}

esp_err_t pf_usb_start(void)
{
    s_saved = nvs_get("usb_mode", PF_USB_NETWORK);
    s_mode = s_saved;
    if (nvs_get("usb_once", 0)) {       /* one boot as serial (for esptool) */
        nvs_set("usb_once", 0);
        s_mode = PF_USB_SERIAL;
        ESP_LOGW(TAG, "USB serial for this boot only");
    }
    if (s_mode == PF_USB_NETWORK && start_network() == ESP_OK) {
        return ESP_OK;
    }
    s_mode = PF_USB_SERIAL;
    pf_board_set_usb_probe(probe_jtag);
    return ESP_OK;
}

void pf_usb_get_status(pf_usb_status_t *out)
{
    out->mode = s_mode;
    out->saved = s_saved;
    out->connected = s_mode == PF_USB_NETWORK ? tud_mounted() : usb_serial_jtag_is_connected();
    out->link_up = s_mode == PF_USB_NETWORK && s_link && tud_mounted();
}

esp_err_t pf_usb_set_mode(pf_usb_mode_t mode)
{
    s_saved = mode;
    nvs_set("usb_mode", mode);
    return ESP_OK;
}

/* ---- keyboard mode ---- */

esp_err_t pf_usb_keyboard_start(void)
{
    if (s_keyboard) {
        return ESP_OK;
    }
    if (s_mode == PF_USB_NETWORK) {
        pf_usb_drive_stop();
        s_keyboard = true;                     /* watch_usb leaves the netif alone from now */
        if (s_was_mounted) {
            esp_netif_action_disconnected(s_netif, NULL, 0, NULL);
            s_was_mounted = false;
        }
        s_link = false;
        vTaskDelay(pdMS_TO_TICKS(50));
        txq_flush();
        esp_err_t err = tinyusb_driver_uninstall();
        if (err != ESP_OK) {
            ESP_LOGE(TAG, "keyboard: network off: %s", esp_err_to_name(err));
            s_keyboard = false;
            return err;
        }
    } else {
        s_keyboard = true;                     /* takes the PHY from the USB-Serial-JTAG */
    }
    tinyusb_config_t tcfg = TINYUSB_DEFAULT_CONFIG();
    tcfg.descriptor.device = &s_dev_kbd;
    tcfg.descriptor.full_speed_config = s_kbd_cfg_desc;
    tcfg.descriptor.string = s_strings;
    tcfg.descriptor.string_count = STR_COUNT;
    esp_err_t err = tinyusb_driver_install(&tcfg);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "keyboard: %s", esp_err_to_name(err));
        s_keyboard = false;
        pf_usb_keyboard_stop();                /* put the port back */
        return err;
    }
    pf_board_set_usb_probe(probe_tinyusb);
    ESP_LOGI(TAG, "USB keyboard on");
    return ESP_OK;
}

bool pf_usb_keyboard_ready(void)
{
    return s_keyboard && tud_mounted() && tud_hid_ready();
}

bool pf_usb_keyboard_send(uint8_t mods, uint8_t code)
{
    if (!pf_usb_keyboard_ready()) {
        return false;
    }
    if (tud_suspended()) {
        tud_remote_wakeup();
    }
    uint8_t keys[6] = {code, 0, 0, 0, 0, 0};
    for (int i = 0; i < 20 && !tud_hid_ready(); i++) {
        vTaskDelay(pdMS_TO_TICKS(2));
    }
    return tud_hid_keyboard_report(0, mods, code ? keys : NULL);
}

void pf_usb_keyboard_stop(void)
{
    if (s_keyboard) {
        tinyusb_driver_uninstall();
        s_keyboard = false;
    }
    if (s_mode == PF_USB_NETWORK && s_net_ready) {
        if (install_net_usb() == ESP_OK) {
            ESP_LOGI(TAG, "USB network back");
        }
    } else {
        /* the internal PHY back to the USB-Serial-JTAG: the serial port shows up again */
        usb_serial_jtag_ll_phy_enable_external(false);
        pf_board_set_usb_probe(probe_jtag);
    }
}

void pf_usb_reboot_serial_once(void)
{
    nvs_set("usb_once", 1);
    vTaskDelay(pdMS_TO_TICKS(200));
    esp_restart();
}
