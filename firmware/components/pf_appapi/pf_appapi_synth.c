/*
 * The synthesizer for apps (sdk/c/include/synth.h, Python's synth module): the pf_synth
 * engine on the speaker, from a task of its own. Opens on first use; pf_appapi_reset()
 * (the app ended) closes it.
 */
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "pf_appapi.h"
#include "pf_synth.h"

#define SYN_DIR "/sdcard/CardputerIDE/synth"

static pf_synth_t *s_syn;
static pf_instr_t s_in;
static volatile bool s_quit, s_done;

static void synth_task(void *arg)
{
    int16_t *mono = malloc(256 * sizeof(int16_t)), *st = malloc(512 * sizeof(int16_t));
    while (mono && st && !s_quit) {
        pf_synth_render(s_syn, mono, 256);
        for (int i = 0; i < 256; i++) {
            st[2 * i] = st[2 * i + 1] = mono[i];
        }
        size_t w;
        if (pf_appapi_audio_write(st, 512 * sizeof(int16_t), &w, 200) != ESP_OK) {
            vTaskDelay(pdMS_TO_TICKS(20));   /* the app took the speaker for itself */
        }
    }
    free(mono);
    free(st);
    s_done = true;
    vTaskDelete(NULL);
}

esp_err_t pf_app_synth_open(void)
{
    if (s_syn) {
        return ESP_OK;
    }
    s_syn = pf_synth_new();
    if (!s_syn) {
        return ESP_ERR_NO_MEM;
    }
    esp_err_t err = pf_appapi_audio_open(true, PF_SYNTH_RATE, 2);
    if (err == ESP_OK) {
        s_quit = s_done = false;
        if (xTaskCreatePinnedToCore(synth_task, "app_synth", 3072, NULL, 6, NULL, 1) != pdPASS) {
            pf_appapi_audio_close(true);
            err = ESP_ERR_NO_MEM;
        }
    }
    if (err != ESP_OK) {
        pf_synth_free(s_syn);
        s_syn = NULL;
        return err;
    }
    s_in = PF_SYNTH_PRESETS[0];
    pf_synth_set_instr(s_syn, &s_in);
    return ESP_OK;
}

void pf_app_synth_reset(void)
{
    if (!s_syn) {
        return;
    }
    s_quit = true;
    for (int i = 0; i < 100 && !s_done; i++) {
        vTaskDelay(pdMS_TO_TICKS(5));
    }
    pf_appapi_audio_close(true);
    pf_synth_free(s_syn);
    s_syn = NULL;
}

/* a saved sound's name: letters, digits, "-", "_" only (no paths) */
static bool plain_name(const char *n)
{
    if (!*n || strlen(n) > 32) {
        return false;
    }
    for (; *n; n++) {
        if (!isalnum((unsigned char)*n) && *n != '-' && *n != '_') {
            return false;
        }
    }
    return true;
}

esp_err_t pf_app_synth_instrument(const char *name)
{
    esp_err_t err = pf_app_synth_open();
    if (err != ESP_OK) {
        return err;
    }
    const pf_instr_t *p = pf_synth_preset(name);
    if (p) {
        s_in = *p;
    } else {
        char path[96];
        pf_instr_t in = PF_SYNTH_PRESETS[0];
        if (!plain_name(name)) {
            return ESP_ERR_NOT_FOUND;
        }
        snprintf(path, sizeof(path), SYN_DIR "/sounds/%s.syn", name);
        if (!pf_instr_load(&in, path)) {
            return ESP_ERR_NOT_FOUND;
        }
        s_in = in;
    }
    pf_synth_set_instr(s_syn, &s_in);
    return ESP_OK;
}

esp_err_t pf_app_synth_set(const char *key, float v)
{
    esp_err_t err = pf_app_synth_open();
    if (err != ESP_OK) {
        return err;
    }
    if (!pf_instr_set(&s_in, key, v)) {
        return ESP_ERR_INVALID_ARG;
    }
    pf_synth_set_instr(s_syn, &s_in);
    return ESP_OK;
}

esp_err_t pf_app_synth_play(const char *music, char *errmsg, size_t n)
{
    esp_err_t err = pf_app_synth_open();
    if (err != ESP_OK) {
        snprintf(errmsg, n, "no speaker");
        return err;
    }
    return pf_synth_play(s_syn, music, errmsg, n) ? ESP_OK : ESP_ERR_INVALID_ARG;
}

esp_err_t pf_app_synth_play_file(const char *name, char *errmsg, size_t n)
{
    char path[96];
    if (!plain_name(name)) {
        snprintf(errmsg, n, "bad name");
        return ESP_ERR_INVALID_ARG;
    }
    snprintf(path, sizeof(path), SYN_DIR "/melodies/%s.txt", name);
    FILE *f = fopen(path, "r");
    if (!f) {
        snprintf(errmsg, n, "no melody %.40s", name);
        return ESP_ERR_NOT_FOUND;
    }
    char *text = malloc(16384);
    size_t len = text ? fread(text, 1, 16383, f) : 0;
    fclose(f);
    if (!text) {
        return ESP_ERR_NO_MEM;
    }
    text[len] = 0;
    const char *snd = strstr(text, "# sound: ");
    if (snd) {
        char nm[33];
        if (sscanf(snd + 9, "%32[^\r\n]", nm) == 1) {
            pf_app_synth_instrument(nm);     /* a sound that is gone: keep the one set */
        }
    }
    esp_err_t err = pf_app_synth_play(text, errmsg, n);
    free(text);
    return err;
}

bool pf_app_synth_playing(void)
{
    return s_syn && pf_synth_busy(s_syn);
}

void pf_app_synth_note_on(int note, int velocity)
{
    if (pf_app_synth_open() == ESP_OK) {
        pf_synth_note_on(s_syn, note, velocity / 127.0f);
    }
}

void pf_app_synth_note_off(int note)
{
    if (s_syn) {
        pf_synth_note_off(s_syn, note);
    }
}

void pf_app_synth_stop(void)
{
    if (s_syn) {
        pf_synth_stop(s_syn);
    }
}
