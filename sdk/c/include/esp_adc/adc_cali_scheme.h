/* CardputerIDE SDK — ESP-IDF esp_adc/adc_cali_scheme.h: the curve fitting scheme
 * (the one the ESP32-S3 has). */
#pragma once
#include "esp_err.h"
#include "esp_adc/adc_oneshot.h"
#include "esp_adc/adc_cali.h"

#define ADC_CALI_SCHEME_CURVE_FITTING_SUPPORTED 1

typedef struct {
    adc_unit_t unit_id;               /*!< ADC_UNIT_1 */
    adc_channel_t chan;               /*!< the channel you read */
    adc_atten_t atten;                /*!< the same range as the channel */
    adc_bitwidth_t bitwidth;          /*!< ADC_BITWIDTH_DEFAULT */
} adc_cali_curve_fitting_config_t;

/** Make a calibration for one channel and range. */
esp_err_t adc_cali_create_scheme_curve_fitting(const adc_cali_curve_fitting_config_t *config, adc_cali_handle_t *ret_handle);
/** Give a calibration back. */
esp_err_t adc_cali_delete_scheme_curve_fitting(adc_cali_handle_t handle);
