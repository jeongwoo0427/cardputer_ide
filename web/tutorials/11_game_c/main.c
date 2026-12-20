/*
 * Tutorial 11 - A small game: Dodge (C)
 *
 * Everything so far in one app:
 *   display (04, 05) + keyboard (06) + sound (08) + time and randomness
 *
 * Blocks fall from the top; move with the arrow keys (Fn + , /) or a / d and don't
 * get hit. Every block that passes scores a point; it gets faster as you go.
 * Enter starts again after a crash; hold G0 to quit.
 *
 * The game loop is the heart of every game: read input -> update the world ->
 * draw -> wait for the next frame. Here a frame is 30 ms.
 *
 * Same game in Python: tutorials/11_game_py
 */
#include <stdio.h>
#include <stdlib.h>
#include "bsp/esp-bsp.h"
#include "esp_codec_dev.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_timer.h"

#define W        BSP_LCD_H_RES
#define H        BSP_LCD_V_RES
#define TOP      16                  /* the score line above the field */
#define PW       24                  /* player size */
#define PH       8
#define BS       12                  /* block size */
#define NBLOCKS  6

#define BG     BSP_RGB565(16, 18, 26)
#define FG     BSP_RGB565(230, 230, 230)
#define PLAYER BSP_RGB565(80, 200, 255)
#define BLOCK  BSP_RGB565(255, 140, 40)
#define HIT    BSP_RGB565(255, 80, 80)

typedef struct { int x, y; bool live; } block_t;

static block_t blocks[NBLOCKS];
static int px, score, speed;
static esp_codec_dev_handle_t spk;
static int16_t snd[160];

/* a short square-wave beep (10 ms chunks) */
static void beep(int hz, int ms)
{
    int period = 16000 / hz;
    for (int done = 0; done < ms; done += 10) {
        for (int i = 0; i < 160; i++) {
            snd[i] = ((done * 16 + i) % period) < period / 2 ? 3000 : -3000;
        }
        esp_codec_dev_write(spk, snd, sizeof(snd));
    }
}

static void reset(void)
{
    bsp_display_fill_rect(0, 0, W, H, BG);
    px = (W - PW) / 2;
    score = 0;
    speed = 2;
    for (int i = 0; i < NBLOCKS; i++) {
        blocks[i].live = false;
    }
}

static void draw_score(void)
{
    char t[24];
    snprintf(t, sizeof(t), "score %d", score);
    bsp_display_text(4, 2, t, FG, BG, 0);
}

int main(void)
{
    esp_lcd_panel_handle_t panel;
    ESP_ERROR_CHECK(bsp_display_new(NULL, &panel, NULL));
    spk = bsp_audio_codec_speaker_init();
    esp_codec_dev_sample_info_t fs = {.bits_per_sample = 16, .channel = 1, .sample_rate = 16000};
    esp_codec_dev_open(spk, &fs);
    esp_codec_dev_set_out_vol(spk, 50);
    srand((unsigned)esp_timer_get_time());       /* a different game every time */

    reset();
    bool left = false, right = false, over = false;
    int frame = 0;
    while (1) {
        /* 1. input: keep track of which keys are held (presses AND releases) */
        bsp_key_event_t ev;
        while (bsp_keyboard_read(&ev, 0) == ESP_OK) {
            if (ev.key == BSP_KEY_LEFT || ev.key == 'a' || ev.key == ',') left = ev.pressed;
            if (ev.key == BSP_KEY_RIGHT || ev.key == 'd' || ev.key == '/') right = ev.pressed;
            if (over && ev.pressed && ev.key == BSP_KEY_ENTER) {
                over = false;
                reset();
            }
        }
        if (over) {
            vTaskDelay(pdMS_TO_TICKS(30));
            continue;
        }

        /* 2. update */
        int old_px = px;
        if (left && px > 0) px -= 4;
        if (right && px < W - PW) px += 4;
        if (frame % 25 == 0) {                   /* a new block now and then */
            for (int i = 0; i < NBLOCKS; i++) {
                if (!blocks[i].live) {
                    blocks[i] = (block_t){rand() % (W - BS), TOP, true};
                    break;
                }
            }
        }

        /* 3. draw: erase what moved, draw it at the new place */
        if (px != old_px) {
            bsp_display_fill_rect(old_px, H - PH - 2, PW, PH, BG);
        }
        bsp_display_fill_rect(px, H - PH - 2, PW, PH, PLAYER);
        for (int i = 0; i < NBLOCKS; i++) {
            block_t *b = &blocks[i];
            if (!b->live) {
                continue;
            }
            bsp_display_fill_rect(b->x, b->y, BS, speed, BG);   /* the strip it leaves */
            b->y += speed;
            if (b->y + BS >= H - PH - 2 && b->x + BS > px && b->x < px + PW) {
                bsp_display_fill_rect(b->x, b->y, BS, BS, HIT);
                bsp_display_text(70, 55, "CRASH  Enter: again", HIT, BG, 0);
                beep(150, 300);
                over = true;
                break;
            }
            if (b->y >= H - BS) {                 /* it got past: a point */
                bsp_display_fill_rect(b->x, b->y, BS, H - b->y, BG);
                b->live = false;
                score++;
                draw_score();
                beep(1200, 20);
                if (score % 10 == 0 && speed < 6) speed++;
            } else {
                bsp_display_fill_rect(b->x, b->y, BS, BS, BLOCK);
            }
        }
        if (frame == 0) draw_score();
        frame++;

        /* 4. wait for the next frame */
        vTaskDelay(pdMS_TO_TICKS(30));
    }
}
