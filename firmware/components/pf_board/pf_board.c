#include <dirent.h>
#include <string.h>
#include "driver/i2c_master.h"
#include "driver/sdspi_host.h"
#include "driver/spi_common.h"
#include "esp_vfs_fat.h"
#include "sdmmc_cmd.h"
#include "esp_log.h"
#include "board_pins.h"
#include "pf_board.h"

static const char *TAG = "pf_board";

static i2c_master_bus_handle_t s_i2c;

i2c_master_bus_handle_t pf_board_i2c_bus(void)
{
    if (s_i2c) {
        return s_i2c;
    }
    i2c_master_bus_config_t cfg = {
        .i2c_port = I2C_NUM_0,
        .sda_io_num = BOARD_I2C_SDA,
        .scl_io_num = BOARD_I2C_SCL,
        .clk_source = I2C_CLK_SRC_DEFAULT,
        .glitch_ignore_cnt = 7,
        .flags.enable_internal_pullup = true,
    };
    esp_err_t err = i2c_new_master_bus(&cfg, &s_i2c);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "i2c_new_master_bus failed: %s", esp_err_to_name(err));
        s_i2c = NULL;
    }
    return s_i2c;
}

int pf_board_i2c_scan(uint8_t *found, int max)
{
    i2c_master_bus_handle_t bus = pf_board_i2c_bus();
    if (!bus) {
        return -1;
    }
    int n = 0;
    for (uint8_t addr = 0x08; addr <= 0x77; addr++) {
        if (i2c_master_probe(bus, addr, 20) == ESP_OK) {
            ESP_LOGI(TAG, "i2c device at 0x%02X", addr);
            if (n < max) {
                found[n] = addr;
            }
            n++;
        }
    }
    return n;
}

esp_err_t pf_board_sd_mount(pf_sd_info_t *info)
{
    memset(info, 0, sizeof(*info));

    spi_bus_config_t bus = {
        .mosi_io_num = BOARD_SD_MOSI,
        .miso_io_num = BOARD_SD_MISO,
        .sclk_io_num = BOARD_SD_SCLK,
        .quadwp_io_num = -1,
        .quadhd_io_num = -1,
        .max_transfer_sz = 4096,
    };
    esp_err_t err = spi_bus_initialize(BOARD_SD_SPI_HOST, &bus, SPI_DMA_CH_AUTO);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "sd spi bus init failed: %s", esp_err_to_name(err));
        return err;
    }

    sdmmc_host_t host = SDSPI_HOST_DEFAULT();
    host.slot = BOARD_SD_SPI_HOST;

    sdspi_device_config_t slot = SDSPI_DEVICE_CONFIG_DEFAULT();
    slot.gpio_cs = BOARD_SD_CS;
    slot.host_id = BOARD_SD_SPI_HOST;

    esp_vfs_fat_mount_config_t mount = {
        .format_if_mount_failed = false,
        .max_files = 5,
        .allocation_unit_size = 16 * 1024,
    };

    sdmmc_card_t *card = NULL;
    err = esp_vfs_fat_sdspi_mount("/sdcard", &host, &slot, &mount, &card);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "sd mount failed: %s", esp_err_to_name(err));
        spi_bus_free(BOARD_SD_SPI_HOST);
        return err;
    }

    info->mounted = true;
    info->size_bytes = (uint64_t)card->csd.capacity * card->csd.sector_size;
    strlcpy(info->name, card->cid.name, sizeof(info->name));

    DIR *dir = opendir("/sdcard");
    if (dir) {
        while (readdir(dir) != NULL) {
            info->root_entries++;
        }
        closedir(dir);
    }
    sdmmc_card_print_info(stdout, card);
    return ESP_OK;
}
