/* Lesson-style test: structs, unions, enums, volatile, bit ops, designated
 * initializers, function pointers, static tables, ESP-IDF style calls. */
#include <stdio.h>
#include <string.h>
#include <stdint.h>
#include <stdbool.h>
#include "driver/gpio.h"
#include "driver/i2c_master.h"
#include "freertos/task.h"
#include "soc/soc.h"

#define TCA8418_ADDR 0x34
#define REG_KEY_LCK_EC 0x03

typedef union { uint8_t raw; struct { unsigned count : 4; unsigned lock : 4; } f; } key_lck_ec_t;

typedef enum { STATE_IDLE, STATE_BLINK, STATE_DONE } state_t;
typedef struct { state_t state; int count; void (*on_tick)(int); } fsm_t;

static const char *const k_names[] = { "idle", "blink", "done" };
static volatile uint32_t s_ticks;

static void tick_cb(int n) { s_ticks += (uint32_t)n; }

static uint16_t crc16_modbus(const uint8_t *p, size_t len)
{
    uint16_t crc = 0xFFFF;
    while (len--) {
        crc ^= *p++;
        for (int i = 0; i < 8; i++)
            crc = (crc & 1) ? (uint16_t)((crc >> 1) ^ 0xA001) : (uint16_t)(crc >> 1);
    }
    return crc;
}

int main(int argc, char *argv[])
{
    gpio_config_t io = {
        .pin_bit_mask = 1ULL << 38,
        .mode = GPIO_MODE_OUTPUT,
    };
    ESP_ERROR_CHECK(gpio_config(&io));

    fsm_t fsm = { .state = STATE_BLINK, .count = 0, .on_tick = tick_cb };
    while (fsm.state != STATE_DONE) {
        gpio_set_level(38, fsm.count & 1);
        fsm.on_tick(2);
        vTaskDelay(pdMS_TO_TICKS(100));
        if (++fsm.count >= 6) fsm.state = STATE_DONE;
    }
    printf("fsm %s after %d steps, ticks=%u\n", k_names[fsm.state], fsm.count, (unsigned)s_ticks);

    REG_WRITE(GPIO_OUT1_W1TS_REG, BIT(38 - 32));     /* set G38 via register */
    printf("reg=0x%08x\n", (unsigned)REG_READ(GPIO_OUT1_W1TS_REG));

    i2c_master_bus_config_t bus_cfg = { .i2c_port = 0, .sda_io_num = 8, .scl_io_num = 9,
                                        .glitch_ignore_cnt = 7, .flags.enable_internal_pullup = 1 };
    i2c_master_bus_handle_t bus;
    ESP_ERROR_CHECK(i2c_new_master_bus(&bus_cfg, &bus));
    i2c_device_config_t dev_cfg = { .device_address = TCA8418_ADDR, .scl_speed_hz = 400000 };
    i2c_master_dev_handle_t kbd;
    ESP_ERROR_CHECK(i2c_master_bus_add_device(bus, &dev_cfg, &kbd));
    uint8_t reg = REG_KEY_LCK_EC;
    key_lck_ec_t v;
    ESP_ERROR_CHECK(i2c_master_transmit_receive(kbd, &reg, 1, &v.raw, 1, 100));
    printf("events pending: %u (raw 0x%02x)\n", v.f.count, v.raw);
    i2c_del_master_bus(bus);

    uint8_t frame[] = { 0x01, 0x03, 0x00, 0x00, 0x00, 0x0A };
    printf("modbus crc=0x%04x\n", crc16_modbus(frame, sizeof frame));
    float f = 3.3f * 1023 / 4096; double d = f * 2.0;
    printf("adc %.3f %.3f argc=%d argv0=%s\n", f, d, argc, argc > 0 ? argv[0] : "?");
    return 7;
}
