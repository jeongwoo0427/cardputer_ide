/*
 * Tutorial 12 - Files on the SD card (C)
 *
 * What you learn
 *   - fopen / fprintf / fgets / fclose: the C standard library's files
 *   - "r" read, "w" write (replaces the file), "a" append (adds to the end)
 *   - mkdir and stat: making a folder, checking whether something exists
 *   - keeping data between runs: a counter that goes up every time you run this
 *
 * The SD card is /sdcard, as in ESP-IDF. Apps can read and write the whole card,
 * so be careful with remove(): don't delete the IDE's own files (CardputerIDE/).
 * Always use full paths ("/sdcard/..."); there is no current folder in C apps.
 *
 * Files an app leaves open are closed when it ends, but fclose() as soon as you're
 * done is the habit to have: until then the data may still be in a buffer.
 *
 * Same lesson in Python: tutorials/12_files_py
 */
#include <stdio.h>
#include <sys/stat.h>
#include "bsp/esp-bsp.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#define DIR_PATH  "/sdcard/tutorial_data"
#define COUNT     DIR_PATH "/count.txt"
#define LOG       DIR_PATH "/log.txt"

int main(void)
{
    /* 1. the folder: make it if stat() says it isn't there */
    struct stat st;
    if (stat(DIR_PATH, &st) != 0) {
        mkdir(DIR_PATH, 0777);
        printf("made %s\n", DIR_PATH);
    }

    /* 2. read the counter (a missing file means this is the first run) */
    int runs = 0;
    FILE *f = fopen(COUNT, "r");
    if (f) {
        fscanf(f, "%d", &runs);
        fclose(f);
    }
    runs++;

    /* 3. write it back: "w" replaces what was there */
    f = fopen(COUNT, "w");
    if (!f) {
        printf("can't write %s (is there an SD card?)\n", COUNT);
        return 1;
    }
    fprintf(f, "%d\n", runs);
    fclose(f);

    /* 4. add a line to the log: "a" appends */
    f = fopen(LOG, "a");
    fprintf(f, "run %d at %lld ms after boot\n", runs, (long long)(esp_timer_get_time() / 1000));
    fclose(f);

    /* 5. read the log back, line by line */
    printf("this app has run %d time%s\n", runs, runs == 1 ? "" : "s");
    f = fopen(LOG, "r");
    char line[80];
    int n = 0;
    while (fgets(line, sizeof line, f)) {
        n++;
        printf("  %s", line);
    }
    /* where are we in the file? at the end: that's its size */
    long size = ftell(f);
    fclose(f);
    printf("%d lines, %ld bytes\n", n, size);

    /* 6. and on the screen */
    esp_lcd_panel_handle_t panel;
    bsp_display_new(NULL, &panel, NULL);
    bsp_display_fill_rect(0, 0, 240, 135, BSP_RGB565(16, 18, 26));
    char msg[32];
    snprintf(msg, sizeof msg, "run #%d", runs);
    bsp_display_text(8, 40, msg, BSP_RGB565(255, 140, 40), BSP_RGB565(16, 18, 26), 1);
    bsp_display_text(8, 80, "saved in " DIR_PATH, BSP_RGB565(150, 155, 170), BSP_RGB565(16, 18, 26), 0);
    vTaskDelay(pdMS_TO_TICKS(3000));
    return 0;
}
