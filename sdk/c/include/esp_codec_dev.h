/* CardputerIDE SDK — esp_codec_dev (Espressif's audio codec component): play and record
 * through the ES8311 codec. Get a handle from bsp_audio_codec_speaker_init() or
 * bsp_audio_codec_microphone_init(), open it with a sample format, then write / read
 * 16-bit samples. Speaker and microphone share pins: one is open at a time. */
#pragma once
#include <stdint.h>

#define ESP_CODEC_DEV_OK            0
#define ESP_CODEC_DEV_DRV_ERR      -1
#define ESP_CODEC_DEV_INVALID_ARG  -2
#define ESP_CODEC_DEV_WRONG_STATE  -6

/** A codec device (speaker or microphone). */
typedef struct esp_codec_dev_t *esp_codec_dev_handle_t;

/** Sample format for esp_codec_dev_open(). */
typedef struct {
    uint8_t bits_per_sample;          /*!< 16 */
    uint8_t channel;                  /*!< 1 (mono) or 2 (stereo, left/right interleaved) */
    uint16_t channel_mask;            /*!< 0 */
    uint32_t sample_rate;             /*!< 8000 - 48000 Hz */
    int mclk_multiple;                /*!< 0 */
} esp_codec_dev_sample_info_t;

/** Start the codec with this format. */
int esp_codec_dev_open(esp_codec_dev_handle_t codec, esp_codec_dev_sample_info_t *fs);
/** This app's share of the speaker volume, 0-100 (100 = the user's volume: Fn+[ / Fn+]). */
int esp_codec_dev_set_out_vol(esp_codec_dev_handle_t codec, int volume);
/** Microphone gain in dB (0-30). */
int esp_codec_dev_set_in_gain(esp_codec_dev_handle_t codec, float db_value);
/** Play samples (blocks until they are queued). len is in bytes. */
int esp_codec_dev_write(esp_codec_dev_handle_t codec, void *data, int len);
/** Record samples (blocks until len bytes are read). */
int esp_codec_dev_read(esp_codec_dev_handle_t codec, void *data, int len);
/** Stop the codec. */
int esp_codec_dev_close(esp_codec_dev_handle_t codec);
/** Free the handle (closes it first). */
void esp_codec_dev_delete(esp_codec_dev_handle_t codec);
