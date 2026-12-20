/* CardputerIDE SDK — ESP-IDF esp_adc/adc_cali.h: raw ADC readings to millivolts,
 * with the chip's factory calibration. */
#pragma once
#include "esp_err.h"
/** A calibration made with adc_cali_create_scheme_curve_fitting(). */
typedef struct adc_cali_scheme_t *adc_cali_handle_t;
/** Raw reading -> millivolts at the pin. */
esp_err_t adc_cali_raw_to_voltage(adc_cali_handle_t handle, int raw, int *voltage);
