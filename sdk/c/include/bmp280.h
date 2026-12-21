/* CardputerIDE SDK - Bosch BMP280 air pressure and temperature sensor (I2C, 0x76 or 0x77).
 * Header only, on driver/i2c_master.h. Found in M5Stack's ENV II and ENV IV units (with an SHT
 * humidity sensor, see sht3x.h) and BMP280 boards; plug them into the Grove port.
 *
 *     bmp280_t bmp;
 *     bmp280_init(&bmp, bus, BMP280_ADDR);        // bus: see sht3x.h
 *     float t, pa;
 *     bmp280_read(&bmp, &t, &pa);                 // pa / 100 = hPa
 *     float m = bmp280_altitude(pa, 101325);      // metres, against sea-level pressure
 */
#pragma once
#include <math.h>
#include <stdint.h>
#include "esp_err.h"
#include "driver/i2c_master.h"

#define BMP280_ADDR     0x76
#define BMP280_ADDR_ALT 0x77

typedef struct {
    i2c_master_dev_handle_t dev;
    uint16_t t1;
    int16_t t2, t3;
    uint16_t p1;
    int16_t p2, p3, p4, p5, p6, p7, p8, p9;
} bmp280_t;

static inline esp_err_t bmp280_regs(bmp280_t *b, uint8_t reg, uint8_t *out, int n)
{
    return i2c_master_transmit_receive(b->dev, &reg, 1, out, n, 100);
}

/** Add the sensor, check its id and start continuous measurement (temperature x2, pressure x16
 *  oversampling, IIR filter 16). ESP_ERR_NOT_FOUND: a chip that isn't a BMP280 answered. */
static inline esp_err_t bmp280_init(bmp280_t *b, i2c_master_bus_handle_t bus, uint8_t addr)
{
    i2c_device_config_t dc = {.dev_addr_length = I2C_ADDR_BIT_LEN_7, .device_address = addr, .scl_speed_hz = 100000};
    esp_err_t err = i2c_master_bus_add_device(bus, &dc, &b->dev);
    uint8_t id = 0, c[24];
    if (err == ESP_OK) {
        err = bmp280_regs(b, 0xD0, &id, 1);
    }
    if (err == ESP_OK && id != 0x58) {
        err = ESP_ERR_NOT_FOUND;
    }
    if (err == ESP_OK) {
        err = bmp280_regs(b, 0x88, c, 24);   /* calibration, little-endian */
    }
    if (err != ESP_OK) {
        return err;
    }
#define BMP280_U16(i) (uint16_t)(c[i] | (c[(i) + 1] << 8))
    b->t1 = BMP280_U16(0);
    b->t2 = (int16_t)BMP280_U16(2);
    b->t3 = (int16_t)BMP280_U16(4);
    b->p1 = BMP280_U16(6);
    b->p2 = (int16_t)BMP280_U16(8);
    b->p3 = (int16_t)BMP280_U16(10);
    b->p4 = (int16_t)BMP280_U16(12);
    b->p5 = (int16_t)BMP280_U16(14);
    b->p6 = (int16_t)BMP280_U16(16);
    b->p7 = (int16_t)BMP280_U16(18);
    b->p8 = (int16_t)BMP280_U16(20);
    b->p9 = (int16_t)BMP280_U16(22);
#undef BMP280_U16
    uint8_t cfg[2] = {0xF5, 0x10};           /* standby 0.5 ms, filter x16 */
    uint8_t meas[2] = {0xF4, 0x57};          /* osrs_t x2, osrs_p x16, normal mode */
    err = i2c_master_transmit(b->dev, cfg, 2, 100);
    if (err == ESP_OK) {
        err = i2c_master_transmit(b->dev, meas, 2, 100);
    }
    return err;
}

/** The latest measurement: degrees Celsius and pascals. Either pointer may be NULL.
 *  (Compensation formulas from the BMP280 datasheet, section 8.1.) */
static inline esp_err_t bmp280_read(bmp280_t *b, float *temp_c, float *pressure_pa)
{
    uint8_t r[6];
    esp_err_t err = bmp280_regs(b, 0xF7, r, 6);
    if (err != ESP_OK) {
        return err;
    }
    int32_t adc_p = (r[0] << 12) | (r[1] << 4) | (r[2] >> 4);
    int32_t adc_t = (r[3] << 12) | (r[4] << 4) | (r[5] >> 4);
    double v1 = (adc_t / 16384.0 - b->t1 / 1024.0) * b->t2;
    double v2 = (adc_t / 131072.0 - b->t1 / 8192.0) * (adc_t / 131072.0 - b->t1 / 8192.0) * b->t3;
    double t_fine = v1 + v2;
    if (temp_c) {
        *temp_c = (float)(t_fine / 5120.0);
    }
    if (pressure_pa) {
        v1 = t_fine / 2.0 - 64000.0;
        v2 = v1 * v1 * b->p6 / 32768.0;
        v2 = v2 + v1 * b->p5 * 2.0;
        v2 = v2 / 4.0 + b->p4 * 65536.0;
        v1 = (b->p3 * v1 * v1 / 524288.0 + b->p2 * v1) / 524288.0;
        v1 = (1.0 + v1 / 32768.0) * b->p1;
        if (v1 == 0) {
            *pressure_pa = 0;
            return ESP_ERR_INVALID_RESPONSE;
        }
        double p = 1048576.0 - adc_p;
        p = (p - v2 / 4096.0) * 6250.0 / v1;
        v1 = b->p9 * p * p / 2147483648.0;
        v2 = p * b->p8 / 32768.0;
        *pressure_pa = (float)(p + (v1 + v2 + b->p7) / 16.0);
    }
    return ESP_OK;
}

/** Height in metres from the pressure, against the sea-level pressure (101325 Pa standard;
 *  your local weather report's value is more accurate). */
static inline float bmp280_altitude(float pressure_pa, float sea_level_pa)
{
    return (float)(44330.0 * (1.0 - pow(pressure_pa / sea_level_pa, 0.1903)));
}

/** Remove the sensor from the bus. */
static inline esp_err_t bmp280_del(bmp280_t *b)
{
    return i2c_master_bus_rm_device(b->dev);
}
