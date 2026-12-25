#pragma once
#include <stdint.h>
typedef int esp_err_t;
#define ESP_OK 0
#define SOC_ADC_DIGI_RESULT_BYTES 4
#define SOC_ADC_DIGI_MAX_BITWIDTH 12
typedef struct adc_continuous_ctx_t *adc_continuous_handle_t;
typedef enum { ADC_UNIT_1, ADC_UNIT_2 } adc_unit_t;
typedef enum { ADC_ATTEN_DB_0, ADC_ATTEN_DB_2_5, ADC_ATTEN_DB_6, ADC_ATTEN_DB_12 } adc_atten_t;
typedef enum { ADC_CONV_SINGLE_UNIT_1 = 1 } adc_digi_convert_mode_t;
typedef enum { ADC_DIGI_OUTPUT_FORMAT_TYPE1, ADC_DIGI_OUTPUT_FORMAT_TYPE2 } adc_digi_output_format_t;
typedef struct { uint8_t atten, channel, unit, bit_width; } adc_digi_pattern_config_t;
typedef struct { union { struct { uint32_t data : 12, reserved12 : 1, channel : 3, unit : 1, reserved17_31 : 15; } type2; uint32_t val; }; } adc_digi_output_data_t;
typedef struct { uint32_t max_store_buf_size, conv_frame_size; struct { uint32_t flush_pool : 1; } flags; } adc_continuous_handle_cfg_t;
typedef struct { uint32_t pattern_num; adc_digi_pattern_config_t *adc_pattern; uint32_t sample_freq_hz; adc_digi_convert_mode_t conv_mode; adc_digi_output_format_t format; } adc_continuous_config_t;
esp_err_t adc_continuous_new_handle(const adc_continuous_handle_cfg_t *, adc_continuous_handle_t *); esp_err_t adc_continuous_config(adc_continuous_handle_t, const adc_continuous_config_t *);
esp_err_t adc_continuous_start(adc_continuous_handle_t); esp_err_t adc_continuous_read(adc_continuous_handle_t, uint8_t *, uint32_t, uint32_t *, uint32_t);
