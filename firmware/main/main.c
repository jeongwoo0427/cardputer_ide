/*
 * cpx platform
 *
 * Boot: LCD -> board check (I2C, SD) -> log capture -> app runner -> Wi-Fi/HTTP.
 * Then the main task owns the LCD and redraws the status screen.
 * Apps are uploaded and started from the Mac with `cpx run <app>`.
 */
#include <stdio.h>
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_app_desc.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_ota_ops.h"
#include "esp_partition.h"
#include "esp_timer.h"
#include "sdkconfig.h"
#include "board_pins.h"
#include "pf_board.h"
#include "pf_crumb.h"
#include "pf_loader.h"
#include "pf_log.h"
#include "pf_net.h"
#include "pf_runner.h"
#include "pf_wasm.h"
#include "pf_ui.h"

static const char *TAG = "cpx";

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
}

static void draw_orientation_test(const char *label)
{
    const int w = BOARD_LCD_WIDTH, h = BOARD_LCD_HEIGHT;
    pf_ui_clear(PF_NAVY);
    pf_ui_text(56, 24, 2, PF_CYAN, PF_NAVY, label);
    pf_ui_fill(0, 0, w, 1, PF_RED);
    pf_ui_fill(0, h - 1, w, 1, PF_RED);
    pf_ui_fill(0, 0, 1, h, PF_GREEN);
    pf_ui_fill(w - 1, 0, 1, h, PF_GREEN);
    pf_ui_text(2, 2, 1, PF_WHITE, PF_NAVY, "TL");
    pf_ui_text(w - 18, h - 10, 1, PF_WHITE, PF_NAVY, "BR");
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

static void draw_status(bool i2c_ok, bool sd_ok)
{
    pf_net_status_t net;
    pf_net_get_status(&net);
    pf_runner_status_t run;
    pf_runner_get_status(&run);

    switch (net.state) {
    case PF_NET_NO_CONFIG:
        pf_ui_rowf(3, PF_RED, PF_BLACK, "wifi: no cpx/wifi.txt");
        pf_ui_rowf(4, PF_GRAY, PF_BLACK, "see docs/P2-TEST.md");
        break;
    case PF_NET_CONNECTING:
        pf_ui_rowf(3, PF_YELLOW, PF_BLACK, "wifi: joining %s", net.ssid);
        pf_ui_rowf(4, PF_GRAY, PF_BLACK, "retries %d", net.retries);
        break;
    case PF_NET_CONNECTED:
        pf_ui_rowf(3, PF_GREEN, PF_BLACK, "wifi: %s", net.ip);
        pf_ui_rowf(4, PF_WHITE, PF_BLACK, "%s.local", net.host);
        break;
    }

    if (run.state == PF_RUN_RUNNING) {
        pf_ui_rowf(6, PF_YELLOW, PF_BLACK, "run #%lu %s", (unsigned long)run.run_id, run.app);
    } else {
        pf_ui_rowf(6, PF_WHITE, PF_BLACK, "ready - cpx run <app>");
    }

    if (run.has_last) {
        const pf_run_result_t *r = &run.last;
        if (r->err != 0) {
            pf_ui_rowf(8, PF_RED, PF_BLACK, "last %s: %.20s", run.app, r->error);
            pf_ui_rowf(9, PF_BLACK, PF_BLACK, " ");
        } else {
            int leak = (int)r->heap_before - (int)r->heap_after;
            pf_ui_rowf(8, PF_GREEN, PF_BLACK, "last %s: rc=%d %lldms", run.app, r->exit_code,
                       (long long)(r->run_us / 1000));
            pf_ui_rowf(9, leak > 0 ? PF_RED : PF_GRAY, PF_BLACK, "  used %uB leak %dB",
                       (unsigned)(r->heap_before - r->heap_loaded), leak);
        }
    }

    pf_ui_rowf(11, PF_GRAY, PF_BLACK, "heap %uK exec %uK",
               (unsigned)(heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT) / 1024),
               (unsigned)(heap_caps_get_free_size(MALLOC_CAP_EXEC) / 1024));
    pf_ui_rowf(12, (i2c_ok && sd_ok) ? PF_GRAY : PF_RED, PF_BLACK, "i2c %s  sd %s",
               i2c_ok ? "ok" : "ERR", sd_ok ? "ok" : "ERR");
    pf_ui_rowf(10, PF_GRAY, PF_BLACK, "up %llus",
               (unsigned long long)(esp_timer_get_time() / 1000000));
}

void app_main(void)
{
    pf_crumb_report_t crash;
    pf_crumb_boot(&crash);   /* read last breadcrumb before anything overwrites it */
    pf_log_init();           /* first, so the whole boot is visible over Wi-Fi too */

    const esp_app_desc_t *app = esp_app_get_description();
    ESP_LOGI(TAG, "cpx platform %s (IDF %s)", app->version, app->idf_ver);
    ESP_LOGI(TAG, "reset reason: %s%s%s", pf_reset_reason_str(crash.reason),
             crash.where[0] ? ", last breadcrumb: " : "", crash.where);
    if (crash.crashed) {
        ESP_LOGE(TAG, "previous run CRASHED at '%s' (%s); boot tests skipped",
                 crash.where[0] ? crash.where : "?", pf_reset_reason_str(crash.reason));
    }
    log_partitions();

    esp_err_t lcd_err = pf_ui_init();
    if (lcd_err == ESP_OK) {
#ifdef CONFIG_PF_LCD_GAP_SWEEP
        for (int gx = CONFIG_PF_LCD_GAP_X - 2; gx <= CONFIG_PF_LCD_GAP_X + 2; gx++) {
            char label[16];
            snprintf(label, sizeof(label), "GAP X %d", gx);
            pf_ui_set_gap(gx, CONFIG_PF_LCD_GAP_Y);
            draw_orientation_test(label);
            vTaskDelay(pdMS_TO_TICKS(3000));
        }
        pf_ui_set_gap(CONFIG_PF_LCD_GAP_X, CONFIG_PF_LCD_GAP_Y);
#endif
        draw_orientation_test("LCD TEST");
        vTaskDelay(pdMS_TO_TICKS(800));
    } else {
        ESP_LOGE(TAG, "LCD init failed: %s", esp_err_to_name(lcd_err));
    }

    bool i2c_ok = check_i2c();
    pf_sd_info_t sd;
    bool sd_ok = pf_board_sd_mount(&sd) == ESP_OK;
    if (sd_ok) {
        ESP_LOGI(TAG, "sd: %llu MB", (unsigned long long)(sd.size_bytes >> 20));
    }

    pf_loader_init();
    pf_wasm_init();
    ESP_ERROR_CHECK(pf_runner_start());
    if (sd_ok) {
        pf_net_start();
    } else {
        ESP_LOGE(TAG, "no SD card: Wi-Fi settings and apps live on the SD card");
    }

    if (lcd_err != ESP_OK) {
        return;
    }
    pf_ui_clear(PF_BLACK);
    pf_ui_text(0, 0, 2, PF_YELLOW, PF_BLACK, "CPX");
    pf_ui_text(56, 4, 1, PF_GRAY, PF_BLACK, app->version);

    /* P3 boot self-test: run SD apps selftest.wasm and crash.wasm if present.
     * The second one must trap without taking the platform down. */
    static const char *const boot_tests[] = {"selftest", "crash"};
    int test_row = 13;
    if (crash.crashed) {
        /* Don't re-run what just crashed (that is how a boot loop starts). */
        pf_ui_rowf(13, PF_RED, PF_BLACK, "LAST BOOT CRASHED: %.11s", pf_reset_reason_str(crash.reason));
        pf_ui_rowf(14, PF_RED, PF_BLACK, "at %.27s", crash.where[0] ? crash.where : "?");
        pf_ui_rowf(15, PF_YELLOW, PF_BLACK, "tests skipped; power-cycle=retry");
    }
    for (int i = 0; sd_ok && !crash.crashed && i < 2; i++) {
        char path[64];
        if (pf_app_find(boot_tests[i], path, sizeof(path)) == PF_APP_NONE) {
            continue;
        }
        uint32_t id;
        char crumb[24];
        snprintf(crumb, sizeof(crumb), "boot:%s", boot_tests[i]);
        pf_crumb_set(crumb);
        if (pf_runner_submit(boot_tests[i], "boot test", &id) != ESP_OK) {
            continue;
        }
        pf_runner_status_t st;
        do {
            draw_status(i2c_ok, sd_ok);
            vTaskDelay(pdMS_TO_TICKS(200));
            pf_runner_get_status(&st);
        } while (st.done_id < id);
        const pf_run_result_t *r = &st.last;
        if (r->err == 0) {
            pf_ui_rowf(test_row++, PF_GREEN, PF_BLACK, "%s: rc=%d used %uK", boot_tests[i],
                       r->exit_code, (unsigned)((r->heap_before - r->heap_loaded) / 1024));
        } else {
            /* crash.wasm is expected to trap; anything else failing is red */
            uint16_t c = i == 1 ? PF_GREEN : PF_RED;
            pf_ui_rowf(test_row++, c, PF_BLACK, "%s: %s", boot_tests[i],
                       i == 1 ? "trapped (expected)" : "FAILED");
            pf_ui_rowf(15, c, PF_BLACK, "%.30s", r->error);
            ESP_LOGW(TAG, "boot test %s: %s", boot_tests[i], r->error);
        }
    }

    pf_crumb_clear();

    while (1) {
        draw_status(i2c_ok, sd_ok);
        vTaskDelay(pdMS_TO_TICKS(500));
    }
}
