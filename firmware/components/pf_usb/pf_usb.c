/*
 * USB network device (CDC-NCM via TinyUSB) with its own lwIP interface and a
 * DHCP server, so the HTTP API / web IDE / mDNS work over a cable.
 */
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "esp_log.h"
#include "esp_mac.h"
#include "esp_netif.h"
#include "esp_system.h"
#include "nvs.h"
#include "driver/usb_serial_jtag.h"
#include "tinyusb.h"
#include "tinyusb_default_config.h"
#include "tinyusb_net.h"
#include "pf_board.h"
#include "pf_net.h"
#include "pf_usb.h"

static const char *TAG = "pf_usb";
#define NVS_NS "cpx"

static pf_usb_mode_t s_mode, s_saved;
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

/* ---- lwIP side ---- */

static esp_err_t netif_tx(void *h, void *buffer, size_t len)
{
    (void)h;
    if (!s_link) {
        return ESP_OK;          /* drop quietly while the host is away */
    }
    esp_err_t err = tinyusb_net_send_sync(buffer, (uint16_t)len, NULL, pdMS_TO_TICKS(100));
    return err == ESP_ERR_TIMEOUT ? ESP_OK : err;
}

static void netif_free_rx(void *h, void *buffer)
{
    (void)h;
    free(buffer);
}

static esp_err_t usb_rx(void *buffer, uint16_t len, void *ctx)
{
    (void)ctx;
    if (!s_netif) {
        return ESP_OK;
    }
    void *copy = malloc(len);
    if (!copy) {
        return ESP_ERR_NO_MEM;
    }
    memcpy(copy, buffer, len);
    return esp_netif_receive(s_netif, copy, len, copy);
}

static void usb_net_init_cb(void *ctx)
{
    (void)ctx;          /* host (re)opened the interface */
    s_link = true;
}

static bool probe_tinyusb(void) { return tud_mounted(); }
static bool probe_jtag(void) { return usb_serial_jtag_is_connected(); }

static void watch_task(void *arg)
{
    bool was = false;
    while (1) {
        bool m = tud_mounted();
        if (m != was) {
            was = m;
            s_link = m;
            ESP_LOGI(TAG, "USB host %s", m ? "attached" : "detached");
            if (m) {
                esp_netif_action_connected(s_netif, NULL, 0, NULL);
            } else {
                esp_netif_action_disconnected(s_netif, NULL, 0, NULL);
            }
        }
        vTaskDelay(pdMS_TO_TICKS(500));
    }
}

static esp_err_t start_network(void)
{
    const tinyusb_config_t tcfg = TINYUSB_DEFAULT_CONFIG();
    esp_err_t err = tinyusb_driver_install(&tcfg);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "tinyusb: %s", esp_err_to_name(err));
        return err;
    }
    uint8_t mac[6];
    esp_read_mac(mac, ESP_MAC_ETH);

    tinyusb_net_config_t ncfg = {
        .on_recv_callback = usb_rx,
        .on_init_callback = usb_net_init_cb,
    };
    memcpy(ncfg.mac_addr, mac, 6);
    ncfg.mac_addr[0] |= 0x02;       /* host side: locally administered, differs from ours */
    ncfg.mac_addr[5] ^= 0x01;
    err = tinyusb_net_init(&ncfg);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "tinyusb net: %s", esp_err_to_name(err));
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
    xTaskCreate(watch_task, "pf_usb", 3072, NULL, 3, NULL);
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

void pf_usb_reboot_serial_once(void)
{
    nvs_set("usb_once", 1);
    vTaskDelay(pdMS_TO_TICKS(200));
    esp_restart();
}
