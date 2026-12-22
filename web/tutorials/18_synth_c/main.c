/*
 * Tutorial 18 - Synth (C)
 *
 * What you learn
 *   - playing a melody written as text: notes, lengths, chords, rests, tempo
 *   - choosing a sound and turning its knobs
 *   - playing single notes yourself (note on / note off), here from the keyboard
 *
 * The sounds are the Synth app's (Apps > Synth). Make your own there, save it, and use its
 * name here; melodies you record there play with synth_play_file("melody-0001").
 *
 * Same lesson in Python: tutorials/18_synth_py
 */
#include <stdio.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "synth.h"
#include "bsp/esp-bsp.h"

int main(void)
{
    /* 1. a melody: "Ode to Joy". A note's length is in beats, ":2" = two beats. */
    synth_instrument("epiano");
    printf("Ode to Joy on the electric piano\n");
    synth_play("T150 E4 E F G | G F E D | C C D E | E:1.5 D:1/2 D:2");
    synth_wait();

    /* 2. chords: notes joined with "+" sound together */
    synth_instrument("strings");
    printf("chords on strings\n");
    synth_play("T90 C4+E4+G4:2 A3+C4+E4:2 F3+A3+C4:2 G3+B3+D4:2 C4+E4+G4:4");
    synth_wait();

    /* 3. turn a knob while it plays: the filter opens and closes */
    synth_instrument("bass");
    synth_play("T120 C2:1/2 C3 C2 C3 Eb2 Eb3 F2 F3 C2 C3 C2 C3 G1 G2 Bb1 B1");
    for (float cutoff = 200; synth_playing(); cutoff = cutoff > 3000 ? 200 : cutoff * 1.08f) {
        synth_set("cutoff", cutoff);
        vTaskDelay(pdMS_TO_TICKS(40));
    }

    /* 4. play it yourself: A S D F G H J K are C4 to C5, as long as you hold them.
     *    Keys come down and up as two events (tutorial 06). Esc stops the app. */
    synth_instrument("chip");
    printf("hold a s d f g h j k to play, Esc to stop\n");
    static const char KEYS[] = "asdfghjk";
    static const int NOTES[] = {60, 62, 64, 65, 67, 69, 71, 72};
    while (1) {
        bsp_key_event_t ev;
        if (bsp_keyboard_read(&ev, 1000) != ESP_OK) {
            continue;
        }
        for (int i = 0; i < 8; i++) {
            if (ev.key == KEYS[i]) {
                if (ev.pressed) {
                    synth_note_on(NOTES[i], 110);
                } else {
                    synth_note_off(NOTES[i]);
                }
            }
        }
    }
}
