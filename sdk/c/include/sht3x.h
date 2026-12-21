/* CardputerIDE SDK - Sensirion SHT3x / SHT4x temperature and humidity sensors (I2C, 0x44).
 * Header only, on driver/i2c_master.h. Found in M5Stack's ENV II / ENV III (SHT30) and
 * ENV IV (SHT40) units: plug them into the Grove port.
 *
 *     i2c_master_bus_config_t bc = {.i2c_port = 1, .sda_io_num = 2, .scl_io_num = 1,
 *                                   .glitch_ignore_cnt = 7, .flags.enable_internal_pullup = 1};
 *     i2c_master_bus_handle_t bus;
 *     i2c_new_master_bus(&bc, &bus);
 *     sht3x_t sht;
 *     sht3x_init(&sht, bus, SHT3X_ADDR, SHT_MODEL_SHT3X);
 *     float t, rh;
 *     sht3x_read(&sht, &t, &rh);
 */
#pragma once
#include <stdint.h>
#include "esp_err.h"
#include "driver/i2c_master.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#define SHT3X_ADDR 0x44

typedef enum { SHT_MODEL_SHT3X = 3, SHT_MODEL_SHT4X = 4 } sht_model_t;

typedef struct {
    i2c_master_dev_handle_t dev;
    sht_model_t model;
} sht3x_t;

/* CRC-8, polynomial 0x31, start 0xFF (both families) */
static inline uint8_t sht3x_crc(const uint8_t *p)
{
    uint8_t crc = 0xFF;
    for (int i = 0; i < 2; i++) {
        crc ^= p[i];
        for (int b = 0; b < 8; b++) {
            crc = crc & 0x80 ? (uint8_t)((crc << 1) ^ 0x31) : (uint8_t)(crc << 1);
        }
    }
    return crc;
}

/** Add the sensor at addr (usually SHT3X_ADDR) on bus. */
static inline esp_err_t sht3x_init(sht3x_t *s, i2c_master_bus_handle_t bus, uint8_t addr, sht_model_t model)
{
    i2c_device_config_t dc = {.dev_addr_length = I2C_ADDR_BIT_LEN_7, .device_address = addr, .scl_speed_hz = 100000};
    s->model = model;
    return i2c_master_bus_add_device(bus, &dc, &s->dev);
}

/** Measure (about 15 ms): degrees Celsius and % relative humidity. Either pointer may be NULL.
 *  ESP_ERR_INVALID_CRC: the reply was damaged; a failed transfer: no sensor (or another model). */
static inline esp_err_t sht3x_read(sht3x_t *s, float *temp_c, float *humidity)
{
    uint8_t cmd3[2] = {0x24, 0x00};          /* SHT3x: high repeatability, no clock stretching */
    uint8_t cmd4[1] = {0xFD};                /* SHT4x: high precision */
    esp_err_t err = s->model == SHT_MODEL_SHT4X ? i2c_master_transmit(s->dev, cmd4, 1, 100)
                                                : i2c_master_transmit(s->dev, cmd3, 2, 100);
    if (err != ESP_OK) {
        return err;
    }
    vTaskDelay(pdMS_TO_TICKS(20));
    uint8_t r[6];
    err = i2c_master_receive(s->dev, r, 6, 100);
    if (err != ESP_OK) {
        return err;
    }
    if (sht3x_crc(r) != r[2] || sht3x_crc(r + 3) != r[5]) {
        return ESP_ERR_INVALID_CRC;
    }
    float t = -45.0f + 175.0f * (float)((r[0] << 8) | r[1]) / 65535.0f;
    float h = s->model == SHT_MODEL_SHT4X ? -6.0f + 125.0f * (float)((r[3] << 8) | r[4]) / 65535.0f
                                          : 100.0f * (float)((r[3] << 8) | r[4]) / 65535.0f;
    if (h < 0) {
        h = 0;
    }
    if (h > 100) {
        h = 100;
    }
    if (temp_c) {
        *temp_c = t;
    }
    if (humidity) {
        *humidity = h;
    }
    return ESP_OK;
}

/** Remove the sensor from the bus. */
static inline esp_err_t sht3x_del(sht3x_t *s)
{
    return i2c_master_bus_rm_device(s->dev);
}
