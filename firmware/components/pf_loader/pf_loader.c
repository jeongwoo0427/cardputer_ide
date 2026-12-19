/*
 * ELF app loader (P1).
 *
 * Streams an ELF from the SD card with espressif/elf_loader, relocates it into
 * internal executable RAM, runs main(), unloads it, and reports timing and
 * heap usage so leaks show up immediately.
 */
#include <errno.h>
#include <limits.h>
#include <stdio.h>
#include <string.h>
#include "esp_elf.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "driver/gpio.h"
#include "pf_loader.h"

static const char *TAG = "pf_loader";

/*
 * Symbols apps may call in addition to the loader's built-in libc table.
 * P1 keeps this small on purpose; the full ESP-IDF driver set comes in P3.
 */
static const struct esp_elfsym s_pf_symbols[] = {
    ESP_ELFSYM_EXPORT(vTaskDelay),
    ESP_ELFSYM_EXPORT(xTaskGetTickCount),
    ESP_ELFSYM_EXPORT(esp_get_free_heap_size),
    ESP_ELFSYM_EXPORT(heap_caps_get_free_size),
    ESP_ELFSYM_EXPORT(esp_timer_get_time),
    ESP_ELFSYM_EXPORT(gpio_set_level),
    ESP_ELFSYM_EXPORT(gpio_get_level),
    ESP_ELFSYM_END
};

static size_t free_internal(void)
{
    return heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
}

/* ---- file-backed byte source for streaming relocation ---- */

typedef struct {
    FILE  *file;
    size_t size;
} file_src_t;

static size_t src_size(void *ctx)
{
    return ((file_src_t *)ctx)->size;
}

static int src_read(void *ctx, size_t off, void *buf, size_t len)
{
    file_src_t *s = ctx;
    if (off > LONG_MAX) {
        return -EOVERFLOW;
    }
    if (fseek(s->file, (long)off, SEEK_SET) != 0) {
        return -EIO;
    }
    return fread(buf, 1, len, s->file) == len ? 0 : -EIO;
}

static void src_close(void *ctx)
{
    file_src_t *s = ctx;
    if (s->file) {
        fclose(s->file);
        s->file = NULL;
    }
}

void pf_loader_init(void)
{
    int ret = esp_elf_register_symbol(s_pf_symbols);
    if (ret != 0) {
        ESP_LOGE(TAG, "symbol table register failed: %d", ret);
    }
}

void pf_loader_run(const char *path, int argc, char *argv[], pf_run_result_t *res)
{
    memset(res, 0, sizeof(*res));
    res->heap_before = free_internal();

    file_src_t fs = {0};
    fs.file = fopen(path, "rb");
    if (!fs.file) {
        ESP_LOGE(TAG, "open %s failed (errno %d)", path, errno);
        res->err = -ENOENT;
        strlcpy(res->error, "file not found", sizeof(res->error));
        return;
    }
    fseek(fs.file, 0, SEEK_END);
    long size = ftell(fs.file);
    fseek(fs.file, 0, SEEK_SET);
    if (size <= 0) {
        fclose(fs.file);
        res->err = -EINVAL;
        return;
    }
    fs.size = (size_t)size;
    res->file_size = fs.size;

    elf_source_t src = {
        .size = src_size,
        .read = src_read,
        .close = src_close,   /* the loader calls this exactly once */
        .ctx = &fs,
    };

    esp_elf_t elf;
    esp_elf_init(&elf);

    int64_t t0 = esp_timer_get_time();
    int ret = esp_elf_relocate_source(&elf, &src);
    res->load_us = esp_timer_get_time() - t0;
    if (ret != 0) {
        ESP_LOGE(TAG, "relocate %s failed: %d", path, ret);
        res->err = ret < 0 ? ret : -ret;
        strlcpy(res->error, "ELF load failed (missing symbol?)", sizeof(res->error));
        esp_elf_deinit(&elf);
        res->heap_after = free_internal();
        return;
    }
    res->heap_loaded = free_internal();
    ESP_LOGI(TAG, "loaded %s (%u bytes) in %lld us, heap %u -> %u",
             path, (unsigned)fs.size, (long long)res->load_us,
             (unsigned)res->heap_before, (unsigned)res->heap_loaded);

    /* Plain C apps have no constructors: call main() directly to get its
     * return value. Otherwise let the loader run the init arrays first. */
    t0 = esp_timer_get_time();
    if (elf.preinit_count == 0 && elf.init_count == 0) {
        res->exit_code = elf.entry(argc, argv);
    } else {
        esp_elf_request(&elf, 0, argc, argv);
    }
    res->run_us = esp_timer_get_time() - t0;

    esp_elf_deinit(&elf);
    res->heap_after = free_internal();

    ESP_LOGI(TAG, "%s exited with %d after %lld us; heap after unload %u (%+d vs before)",
             path, res->exit_code, (long long)res->run_us, (unsigned)res->heap_after,
             (int)res->heap_after - (int)res->heap_before);
}
