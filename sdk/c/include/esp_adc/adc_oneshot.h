/* CardputerIDE SDK — ESP-IDF esp_adc/adc_oneshot.h: one analog reading at a time.
 * ADC1 channels 0-9 are GPIO1-10. Channel 9 (GPIO10) is the battery, through a 1:2
 * divider: double the voltage you read. */
#pragma once
#include <stdint.h>
#include "esp_err.h"

typedef enum { ADC_UNIT_1 = 0, ADC_UNIT_2 } adc_unit_t;
typedef enum {
    ADC_CHANNEL_0 = 0, ADC_CHANNEL_1, ADC_CHANNEL_2, ADC_CHANNEL_3, ADC_CHANNEL_4,
    ADC_CHANNEL_5, ADC_CHANNEL_6, ADC_CHANNEL_7, ADC_CHANNEL_8, ADC_CHANNEL_9
} adc_channel_t;
/** Input range: DB_0 ~0-0.95 V, DB_2_5 ~0-1.25 V, DB_6 ~0-1.75 V, DB_12 ~0-3.1 V. */
typedef enum { ADC_ATTEN_DB_0 = 0, ADC_ATTEN_DB_2_5, ADC_ATTEN_DB_6, ADC_ATTEN_DB_12 } adc_atten_t;
typedef enum { ADC_BITWIDTH_DEFAULT = 0, ADC_BITWIDTH_12 = 12 } adc_bitwidth_t;
typedef enum { ADC_ULP_MODE_DISABLE = 0 } adc_ulp_mode_t;
typedef int adc_oneshot_clk_src_t;
/** A unit made with adc_oneshot_new_unit(). */
typedef struct adc_oneshot_unit_ctx_t *adc_oneshot_unit_handle_t;

typedef struct {
    adc_unit_t unit_id;               /*!< ADC_UNIT_1 (ADC2 is not available) */
    adc_oneshot_clk_src_t clk_src;    /*!< 0 = default */
    adc_ulp_mode_t ulp_mode;          /*!< ADC_ULP_MODE_DISABLE */
} adc_oneshot_unit_init_cfg_t;

typedef struct {
    adc_atten_t atten;                /*!< input range */
    adc_bitwidth_t bitwidth;          /*!< ADC_BITWIDTH_DEFAULT (12 bits: 0-4095) */
} adc_oneshot_chan_cfg_t;

/** Take an ADC unit for one-shot readings. */
esp_err_t adc_oneshot_new_unit(const adc_oneshot_unit_init_cfg_t *init_config, adc_oneshot_unit_handle_t *ret_unit);
/** Set a channel's range before reading it. */
esp_err_t adc_oneshot_config_channel(adc_oneshot_unit_handle_t handle, adc_channel_t channel, const adc_oneshot_chan_cfg_t *config);
/** One raw reading (0-4095). */
esp_err_t adc_oneshot_read(adc_oneshot_unit_handle_t handle, adc_channel_t chan, int *out_raw);
/** Give the unit back. */
esp_err_t adc_oneshot_del_unit(adc_oneshot_unit_handle_t handle);
/** Which unit and channel a GPIO is on. */
esp_err_t adc_oneshot_io_to_channel(int io_num, adc_unit_t *unit_id, adc_channel_t *channel);
