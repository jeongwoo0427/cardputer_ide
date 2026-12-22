/* CardputerIDE SDK - the synthesizer: play notes and melodies on the speaker.
 * The same sound engine as the Synth app (Apps > Synth): two oscillators, a filter, an
 * envelope and an LFO, 8 notes at once. The speaker starts on the first call.
 *
 *     synth_instrument("epiano");
 *     synth_play("T120 C4 E4 G4 C5:2  C4+E4+G4:2");
 *     synth_wait();
 *
 * Music text: tokens separated by spaces (or "|" bar lines)
 *     C4 D#4 Eb5        a note; the octave can be left out (the last one is used; start: 4)
 *     C4:2  E:1/2  G:.5 its length in beats (left out: the last length; start: 1)
 *     C4+E4+G4:2        a chord
 *     R:1  (or -:1)     a rest
 *     T140              tempo in beats per minute (start: 120)
 *     V80               loudness in % (start: 100)
 *     @bass             switch to a built-in sound
 *     # ...             a comment to the end of the line
 *
 * Sounds: epiano organ bass lead pad pluck bell chip strings brass, or one saved in the
 * Synth app (its name). Knobs for synth_set: wave1 wave2 (0 sine, 1 triangle, 2 saw,
 * 3 square, 4 pulse, 5 noise), mix, semi2, detune, attack, decay, sustain, release, cutoff,
 * resonance, env_amt, lfo_target (0 off, 1 pitch, 2 filter, 3 volume), lfo_rate, lfo_depth, gain.
 */
#pragma once
#include "esp_err.h"

/** Start the speaker (the other calls do it too). */
esp_err_t synth_open(void);
/** Choose the sound. ESP_ERR_NOT_FOUND: no sound with that name. */
esp_err_t synth_instrument(const char *name);
/** Turn a knob of the sound, e.g. synth_set("cutoff", 800). */
esp_err_t synth_set(const char *knob, float value);
/** Start playing music text and return at once (it replaces what plays).
 *  ESP_ERR_INVALID_ARG: it can't be read (the reason is printed). */
esp_err_t synth_play(const char *music);
/** Play a melody recorded in the Synth app, e.g. "melody-0001", with its sound. */
esp_err_t synth_play_file(const char *name);
/** 1 while music plays or notes still sound. */
int synth_playing(void);
/** Wait until the music ends (Stop still works). */
void synth_wait(void);
/** Start a note: MIDI number (60 = C4, 61 = C#4 ... 69 = A4), velocity 1..127. */
void synth_note_on(int note, int velocity);
/** Let a note go (it fades with the sound's release). */
void synth_note_off(int note);
/** Stop the music and every note. */
void synth_stop(void);
