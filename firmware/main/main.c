/*
 * CardputerIDE
 *
 * Boot: crash report -> log capture -> LCD -> I2C + keyboard -> SD ->
 * app runtimes (ELF, WebAssembly) -> Wi-Fi (auto-connect / hotspot) + HTTP ->
 * on-device menu.
 */
#include <stdio.h>
#include <sys/stat.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_app_desc.h"
#include "esp_log.h"
#include "esp_ota_ops.h"
#include "esp_partition.h"
#include "esp_timer.h"
#include "esp_heap_caps.h"
#include "board_pins.h"
#include "pf_board.h"
#include "pf_crumb.h"
#include "pf_kbd.h"
#include "pf_loader.h"
#include "pf_log.h"
#include "pf_net.h"
#include "pf_usb.h"
#include "pf_update.h"
#include "esp_wifi.h"
#include "device_api.h"
#include "settings_backup.h"
#include "app_cfg.h"
#include "pf_runner.h"
#include "pf_ui.h"
#include "pf_wasm.h"
#include "ui.h"

static const char *TAG = "cide";

/* (0.8 kept a flash reserve here for M5Launcher; CardputerIDE now owns the flash.) */
static const uint8_t s_flash_reserve[4] = {0xCF};

/* The flasher tool reads these lines from the boot log to find where to
 * write a new platform image. Keep the format. */
static void log_partitions(void)
{
    const esp_partition_t *run = esp_ota_get_running_partition();
    ESP_LOGI(TAG, "running from '%s' @0x%06lx (%lu KB)", run->label,
             (unsigned long)run->address, (unsigned long)(run->size / 1024));
    esp_partition_iterator_t it = esp_partition_find(ESP_PARTITION_TYPE_ANY,
                                                     ESP_PARTITION_SUBTYPE_ANY, NULL);
    for (; it != NULL; it = esp_partition_next(it)) {
        const esp_partition_t *p = esp_partition_get(it);
        ESP_LOGI(TAG, "  part %-16s type=0x%02x sub=0x%02x @0x%06lx %lu KB", p->label,
                 p->type, p->subtype, (unsigned long)p->address, (unsigned long)(p->size / 1024));
    }
    esp_partition_iterator_release(it);
    /* also keeps the reserve from being dropped by --gc-sections */
    ESP_LOGI(TAG, "flash reserve %u KB @%p", (unsigned)(sizeof(s_flash_reserve) / 1024),
             (const void *)s_flash_reserve);
}

static void mark_valid(void *arg)
{
    esp_ota_img_states_t st;
    const esp_partition_t *run = esp_ota_get_running_partition();
    if (esp_ota_get_state_partition(run, &st) == ESP_OK && st == ESP_OTA_IMG_PENDING_VERIFY) {
        esp_ota_mark_app_valid_cancel_rollback();
        ESP_LOGI(TAG, "update confirmed: %s is now the good slot", run->label);
    }
}

/* screen off: Wi-Fi modem power save on; screen on (or dim): off again */
static void on_screen(int state)
{
    pf_net_set_low_power(state == 2);
}

static void before_sleep(void)
{
    pf_kbd_prepare_sleep();
    esp_wifi_stop();
    pf_ui_display_off();
}

#define SPLASH_BG  PF_RGB(16, 18, 26)     /* same as the home screen */
#define SPLASH_MS  2000

/* Logo (the web IDE's icon: a little orange Cardputer with </> on it) + name + version */
static void splash(void)
{
    pf_ui_clear(SPLASH_BG);
    const int w = 60, h = 44, x = (PF_UI_W - w) / 2, y = 14;
    const uint16_t body = PF_RGB(232, 117, 24), scr = PF_RGB(20, 22, 29), keyc = PF_RGB(110, 56, 18);
    pf_ui_fill(x + 3, y, w - 6, h, body);             /* rounded-ish body */
    pf_ui_fill(x, y + 3, w, h - 6, body);
    pf_ui_fill(x + 1, y + 1, w - 2, h - 2, body);
    pf_ui_fill(x + 6, y + 6, w - 12, 20, scr);         /* screen */
    pf_ui_text_aa(x + (w - 3 * 8) / 2, y + 10, &pf_font_s, PF_RGB(255, 180, 107), scr, "</>");
    for (int i = 0; i < 5; i++) {                      /* keys */
        pf_ui_fill(x + 8 + i * 9, y + 30, 6, 3, keyc);
    }
    pf_ui_fill(x + 12, y + 36, w - 24, 3, keyc);
    pf_ui_text_center(66, &pf_font_l, PF_WHITE, SPLASH_BG, "CardputerIDE");
    char v[32];
    snprintf(v, sizeof(v), "v%s", esp_app_get_description()->version);
    pf_ui_text_center(90, &pf_font_s, PF_RGB(110, 116, 132), SPLASH_BG, v);
}

static bool check_i2c(void)
{
    uint8_t found[16];
    int n = pf_board_i2c_scan(found, sizeof(found));
    bool es = false, kbd = false, imu = false;
    for (int i = 0; i < n && i < (int)sizeof(found); i++) {
        es |= found[i] == BOARD_I2C_ADDR_ES8311;
        kbd |= found[i] == BOARD_I2C_ADDR_TCA8418;
        imu |= found[i] == BOARD_I2C_ADDR_BMI270;
    }
    ESP_LOGI(TAG, "i2c: %d device(s), ES8311 %s, TCA8418 %s, BMI270 %s", n,
             es ? "ok" : "MISSING", kbd ? "ok" : "MISSING", imu ? "ok" : "MISSING");
    return es && kbd && imu;
}

/* Free internal RAM after each boot step (for finding what eats memory) */
static void mem(const char *step)
{
    ESP_LOGI(TAG, "mem %-10s free %3u KB, largest %3u KB", step,
             (unsigned)(heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT) / 1024),
             (unsigned)(heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT) / 1024));
}

void app_main(void)
{
    static ui_ctx_t ctx;
    pf_crumb_boot(&ctx.crash);   /* read the last breadcrumb before anything overwrites it */
    pf_log_init();               /* first, so the whole boot is visible over Wi-Fi too */

    const esp_app_desc_t *app = esp_app_get_description();
    ESP_LOGI(TAG, "CardputerIDE %s (IDF %s)", app->version, app->idf_ver);
    ESP_LOGI(TAG, "reset reason: %s%s%s", pf_reset_reason_str(ctx.crash.reason),
             ctx.crash.where[0] ? ", last breadcrumb: " : "", ctx.crash.where);
    if (ctx.crash.crashed) {
        ESP_LOGE(TAG, "previous run CRASHED at '%s' (%s)",
                 ctx.crash.where[0] ? ctx.crash.where : "?", pf_reset_reason_str(ctx.crash.reason));
    }
    log_partitions();
    mem("start");

    if (pf_ui_init() != ESP_OK) {
        ESP_LOGE(TAG, "LCD init failed");
    }
    splash();
    mem("lcd");
    const int64_t splash_t0 = esp_timer_get_time();

    ctx.i2c_ok = check_i2c();
    ctx.kbd_ok = pf_board_i2c_bus() && pf_kbd_init(pf_board_i2c_bus()) == ESP_OK;
    mem("i2c+kbd");

    pf_sd_info_t sd;
    ctx.sd_ok = pf_board_sd_mount(&sd) == ESP_OK;
    mem("sd");
    if (ctx.sd_ok) {
        /* 0.9.2 renamed the SD folder cpx/ -> CardputerIDE/: move it once, contents and all */
        struct stat st_old, st_new;
        if (stat("/sdcard/cpx", &st_old) == 0 && S_ISDIR(st_old.st_mode) && stat("/sdcard/CardputerIDE", &st_new) != 0) {
            int r = rename("/sdcard/cpx", "/sdcard/CardputerIDE");
            ESP_LOGW(TAG, "SD folder cpx/ -> CardputerIDE/: %s", r == 0 ? "moved" : "FAILED");
        }
        ctx.sd_mb = (uint32_t)(sd.size_bytes >> 20);
        ESP_LOGI(TAG, "sd: %lu MB", (unsigned long)ctx.sd_mb);
    }

    pf_loader_init();
    pf_wasm_init();
    mem("wasm+arena");
    ESP_ERROR_CHECK(pf_runner_start());
    mem("runner");
    if (!ctx.sd_ok) {
        ESP_LOGE(TAG, "no SD card: apps live on the SD card (Wi-Fi still works)");
    }
    pf_http_set_extra(device_api_register);   /* /device: settings for the web IDE */
    settings_nvs_start(&ctx.nvs_reset);   /* unreadable NVS is erased (the SD copy follows) */
    if (ctx.sd_ok) {
        ctx.nvs_restored = settings_backup_restore();   /* no settings: back from the SD card */
    }
    pf_net_start();   /* settings in NVS "cide"; imports an old SD wifi.txt once */
    pf_volume_init();
    if (ctx.sd_ok) {
        appcfg_migrate();            /* apps' settings: NVS -> CardputerIDE/config/ (once, before 0.24) */
    }
    mem("net");
    pf_power_set_pre_sleep(before_sleep);
    pf_power_set_state_cb(on_screen);
    pf_power_start(); /* backlight PWM + dim / off / sleep timers (NVS "cide") */
    mem("power");
    pf_usb_start();   /* USB port: network + drive (serial for one boot after Reboot to USB serial) */
    mem("usb");
    if (ctx.sd_ok) {
        pf_update_start();   /* SD skeleton; fetches the web IDE when it is missing */
    }

    /* A new OTA image must prove itself: mark it good after 20 s of running,
     * otherwise a crash/reset before that boots the previous slot again. */
    static esp_timer_handle_t s_valid;
    const esp_timer_create_args_t va = {.callback = mark_valid, .name = "ota_ok"};
    if (esp_timer_create(&va, &s_valid) == ESP_OK) {
        esp_timer_start_once(s_valid, 20 * 1000000LL);
    }

    /* keep the logo up for about 2 s in total */
    int64_t left = SPLASH_MS * 1000LL - (esp_timer_get_time() - splash_t0);
    if (left > 0) {
        vTaskDelay(pdMS_TO_TICKS(left / 1000));
    }
    mem("boot done");
    ESP_LOGI(TAG, "boot done, entering menu");
    if (ctx.sd_ok) {
        settings_backup_start();     /* keeps CardputerIDE/device-settings.txt up to date */
    }
    ui_run(&ctx);
}
