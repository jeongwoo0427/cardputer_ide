/*
 * Tutorial 08 - Making sound (C)
 *
 * What you learn
 *   - digital audio: a stream of samples, here 16 000 numbers a second, each a
 *     16-bit signed value that sets where the speaker cone is
 *   - making a tone: one period of a sine wave repeated at the note's frequency
 *   - Espressif's esp_codec_dev: the board's speaker handle, opened with a sample
 *     format, then esp_codec_dev_write() for the samples
 *
 * The Cardputer's ES8311 codec turns the samples into an analog signal for the
 * speaker. Speaker and microphone share pins, so only one is open at a time.
 *
 * Plays a scale, then a short tune.
 *
 * Same lesson in Python: tutorials/08_sound_py
 */
#include <math.h>
#include <stdio.h>
#include "bsp/esp-bsp.h"
#include "esp_codec_dev.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_log.h"

static const char *TAG = "sound";

#define RATE  16000           /* samples a second */
#define CHUNK 256             /* samples per write */

static esp_codec_dev_handle_t spk;
static int16_t buf[CHUNK];

/* play a sine tone: hz = 0 is silence */
static void tone(float hz, int ms, int volume)
{
    int total = RATE * ms / 1000;
    float phase = 0, step = 2.0f * 3.14159265f * hz / RATE;
    for (int done = 0; done < total; done += CHUNK) {
        for (int i = 0; i < CHUNK; i++) {
            /* fade the last 10 ms out: a sudden stop clicks */
            int left = total - done - i;
            float env = left < RATE / 100 ? (float)left / (RATE / 100) : 1.0f;
            buf[i] = hz > 0 ? (int16_t)(sin(phase) * volume * env) : 0;
            phase += step;
        }
        esp_codec_dev_write(spk, buf, sizeof(buf));     /* blocks until the codec takes it */
    }
}

int main(void)
{
    spk = bsp_audio_codec_speaker_init();
    esp_codec_dev_sample_info_t fs = {
        .bits_per_sample = 16,
        .channel = 1,                 /* mono */
        .sample_rate = RATE,
    };
    if (esp_codec_dev_open(spk, &fs) != ESP_CODEC_DEV_OK) {
        ESP_LOGE(TAG, "the speaker did not start");
        return 1;
    }
    esp_codec_dev_set_out_vol(spk, 60);  /* 0-100 */

    /* a C major scale: each note is the previous times the 12th root of 2, per semitone */
    static const float scale[] = {261.63f, 293.66f, 329.63f, 349.23f, 392.00f, 440.00f, 493.88f, 523.25f};
    ESP_LOGI(TAG, "scale");
    for (int i = 0; i < 8; i++) {
        tone(scale[i], 250, 8000);
    }
    tone(0, 300, 0);

    /* a tune: frequency and length */
    static const struct { float hz; int ms; } tune[] = {
        {392, 200}, {392, 200}, {440, 400}, {392, 400}, {523.25f, 400}, {493.88f, 800},
    };
    ESP_LOGI(TAG, "tune");
    for (size_t i = 0; i < sizeof(tune) / sizeof(tune[0]); i++) {
        tone(tune[i].hz, tune[i].ms, 9000);
        tone(0, 30, 0);
    }
    esp_codec_dev_close(spk);
    return 0;
}
