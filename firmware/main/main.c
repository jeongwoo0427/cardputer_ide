/*
 * cpx platform — P0 diagnostics + P1 ELF test
 *
 * Goal of this milestone: prove the platform installs through M5Launcher and
 * boots on Cardputer ADV, and collect facts needed for P1:
 *   - which partition Launcher put us in and how big it is
 *   - free internal / executable heap (ELF apps will live there)
 *   - LCD orientation and offsets
 *   - internal I2C devices and SD card access
 */
#include <stdio.h>
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_app_desc.h"
#include "esp_chip_info.h"
#include "esp_flash.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_ota_ops.h"
#include "esp_partition.h"
#include "esp_timer.h"
#include "sdkconfig.h"
#include "board_pins.h"
#include "pf_board.h"
#include "pf_ui.h"
#include "pf_loader.h"

#define P1_TEST_APP "/sdcard/cpx/apps/hello.elf"

static const char *TAG = "cpx";

#ifdef CONFIG_ESP_SYSTEM_MEMPROT_FEATURE
#define MEMPROT_STR "on"
#else
#define MEMPROT_STR "off"
#endif

static void log_partitions(void)
{
    ESP_LOGI(TAG, "---- partition table ----");
    esp_partition_iterator_t it = esp_partition_find(ESP_PARTITION_TYPE_ANY,
                                                     ESP_PARTITION_SUBTYPE_ANY, NULL);
    for (; it != NULL; it = esp_partition_next(it)) {
        const esp_partition_t *p = esp_partition_get(it);
        ESP_LOGI(TAG, "  %-16s type=0x%02x sub=0x%02x addr=0x%06lx size=0x%06lx (%lu KB)",
                 p->label, p->type, p->subtype, (unsigned long)p->address,
                 (unsigned long)p->size, (unsigned long)(p->size / 1024));
    }
    esp_partition_iterator_release(it);
}

static void draw_orientation_test(const char *label)
{
    const int w = BOARD_LCD_WIDTH, h = BOARD_LCD_HEIGHT;
    pf_ui_clear(PF_NAVY);
    pf_ui_text(56, 24, 2, PF_CYAN, PF_NAVY, label);
    pf_ui_fill(0, 0, w, 1, PF_RED);         /* top    */
    pf_ui_fill(0, h - 1, w, 1, PF_RED);     /* bottom */
    pf_ui_fill(0, 0, 1, h, PF_GREEN);       /* left   */
    pf_ui_fill(w - 1, 0, 1, h, PF_GREEN);   /* right  */
    pf_ui_text(2, 2, 1, PF_WHITE, PF_NAVY, "TL");
    pf_ui_text(w - 18, h - 10, 1, PF_WHITE, PF_NAVY, "BR");
    pf_ui_text(48, 56, 2, PF_YELLOW, PF_NAVY, "ORIENT TEST");
    pf_ui_text(36, 80, 1, PF_WHITE, PF_NAVY, "red=top/bottom green=L/R");
}

static bool has_addr(const uint8_t *list, int n, uint8_t addr)
{
    for (int i = 0; i < n; i++) {
        if (list[i] == addr) {
            return true;
        }
    }
    return false;
}

void app_main(void)
{
    const esp_app_desc_t *app = esp_app_get_description();
    ESP_LOGI(TAG, "cpx platform %s (IDF %s, built %s %s)",
             app->version, app->idf_ver, app->date, app->time);

    /* ---- LCD ---- */
    esp_err_t lcd_err = pf_ui_init();
    if (lcd_err != ESP_OK) {
        ESP_LOGE(TAG, "LCD init failed: %s", esp_err_to_name(lcd_err));
    } else {
#ifdef CONFIG_PF_LCD_GAP_SWEEP
        /* Sweep the column offset around the default so the right one can be
         * read off the screen: both green lines must touch the edges. */
        for (int gx = CONFIG_PF_LCD_GAP_X - 2; gx <= CONFIG_PF_LCD_GAP_X + 2; gx++) {
            char label[16];
            snprintf(label, sizeof(label), "GAP X %d", gx);
            pf_ui_set_gap(gx, CONFIG_PF_LCD_GAP_Y);
            draw_orientation_test(label);
            vTaskDelay(pdMS_TO_TICKS(3000));
        }
#endif
        pf_ui_set_gap(CONFIG_PF_LCD_GAP_X, CONFIG_PF_LCD_GAP_Y);
        draw_orientation_test("LCD TEST");
        vTaskDelay(pdMS_TO_TICKS(1500));
    }

    /* ---- where Launcher put us ---- */
    const esp_partition_t *run = esp_ota_get_running_partition();
    ESP_LOGI(TAG, "running from '%s' addr=0x%06lx size=%lu KB",
             run->label, (unsigned long)run->address, (unsigned long)(run->size / 1024));
    log_partitions();

    uint32_t flash_size = 0;
    esp_flash_get_size(NULL, &flash_size);

    /* ---- memory ---- */
    size_t heap_free = heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    size_t heap_max = heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    size_t exec_free = heap_caps_get_free_size(MALLOC_CAP_EXEC);
    size_t exec_max = heap_caps_get_largest_free_block(MALLOC_CAP_EXEC);
    ESP_LOGI(TAG, "heap internal free=%u largest=%u | exec free=%u largest=%u | memprot=%s",
             (unsigned)heap_free, (unsigned)heap_max, (unsigned)exec_free,
             (unsigned)exec_max, MEMPROT_STR);

    /* ---- buses ---- */
    uint8_t found[16];
    int n_i2c = pf_board_i2c_scan(found, sizeof(found));
    bool i2c_ok = n_i2c > 0 &&
                  has_addr(found, n_i2c, BOARD_I2C_ADDR_ES8311) &&
                  has_addr(found, n_i2c, BOARD_I2C_ADDR_TCA8418) &&
                  has_addr(found, n_i2c, BOARD_I2C_ADDR_BMI270);
    char i2c_str[32] = "";
    for (int i = 0; i < n_i2c && i < (int)sizeof(found); i++) {
        char tmp[4];
        snprintf(tmp, sizeof(tmp), "%02X ", found[i]);
        strlcat(i2c_str, tmp, sizeof(i2c_str));
    }
    ESP_LOGI(TAG, "i2c: %d device(s): %s -> %s", n_i2c, i2c_str,
             i2c_ok ? "OK (ES8311, TCA8418, BMI270)" : "MISSING expected devices");

    pf_sd_info_t sd;
    esp_err_t sd_err = pf_board_sd_mount(&sd);
    if (sd_err == ESP_OK) {
        ESP_LOGI(TAG, "sd: %s %llu MB, %d entries in /sdcard", sd.name,
                 (unsigned long long)(sd.size_bytes >> 20), sd.root_entries);
    } else {
        ESP_LOGW(TAG, "sd: not mounted (%s)", esp_err_to_name(sd_err));
    }

    ESP_LOGI(TAG, "P0 diagnostics done.");

    if (lcd_err != ESP_OK) {
        return;
    }

    /* ---- status screen ---- */
    pf_ui_clear(PF_BLACK);
    pf_ui_text(0, 0, 2, PF_YELLOW, PF_BLACK, "CPX PLATFORM");
    pf_ui_rowf(2, PF_GRAY, PF_BLACK, "v%s  P1 elf test", app->version);
    pf_ui_rowf(4, PF_WHITE, PF_BLACK, "part %s %luK", run->label,
               (unsigned long)(run->size / 1024));
    pf_ui_rowf(5, PF_WHITE, PF_BLACK, "  @0x%06lx flash %luMB",
               (unsigned long)run->address, (unsigned long)(flash_size >> 20));
    pf_ui_rowf(6, PF_WHITE, PF_BLACK, "heap %uK max %uK",
               (unsigned)(heap_free / 1024), (unsigned)(heap_max / 1024));
    pf_ui_rowf(7, PF_WHITE, PF_BLACK, "exec %uK max %uK mp:%s",
               (unsigned)(exec_free / 1024), (unsigned)(exec_max / 1024), MEMPROT_STR);
    pf_ui_rowf(8, i2c_ok ? PF_GREEN : PF_RED, PF_BLACK, "i2c %s", n_i2c > 0 ? i2c_str : "none");
    if (sd_err == ESP_OK) {
        pf_ui_rowf(9, PF_GREEN, PF_BLACK, "sd  %lluMB %d items",
                   (unsigned long long)(sd.size_bytes >> 20), sd.root_entries);
    } else {
        pf_ui_rowf(9, PF_RED, PF_BLACK, "sd  %s", esp_err_to_name(sd_err));
    }

    /* ---- P1: load and run an ELF app from the SD card ---- */
    pf_loader_init();
    if (sd_err != ESP_OK) {
        pf_ui_rowf(11, PF_RED, PF_BLACK, "elf skipped: no SD");
    } else {
        pf_ui_rowf(11, PF_YELLOW, PF_BLACK, "elf running hello.elf...");
        char *argv[] = {"hello", "from", "cpx", NULL};
        pf_run_result_t r;
        pf_loader_run(P1_TEST_APP, 3, argv, &r);
        if (r.err != 0) {
            pf_ui_rowf(11, PF_RED, PF_BLACK, "elf FAIL err=%d", r.err);
            pf_ui_rowf(12, PF_RED, PF_BLACK, "need %s", "cpx/apps/hello.elf");
        } else {
            int leak = (int)r.heap_before - (int)r.heap_after;
            pf_ui_rowf(11, PF_GREEN, PF_BLACK, "elf OK rc=%d %uB load %lldms",
                       r.exit_code, (unsigned)r.file_size, (long long)(r.load_us / 1000));
            pf_ui_rowf(12, leak > 0 ? PF_RED : PF_GREEN, PF_BLACK, "elf used %uK, leak %dB",
                       (unsigned)((r.heap_before - r.heap_loaded) / 1024), leak);
        }
    }
    ESP_LOGI(TAG, "P1 test done. Please share this whole log.");
    pf_ui_rowf(15, PF_CYAN, PF_BLACK, "send idf.py monitor log");

    while (1) {
        pf_ui_rowf(13, PF_GRAY, PF_BLACK, "uptime %llus",
                   (unsigned long long)(esp_timer_get_time() / 1000000));
        vTaskDelay(pdMS_TO_TICKS(1000));
    }
}
