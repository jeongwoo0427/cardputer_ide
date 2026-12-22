/*
 * pf_synth: a small polyphonic synthesizer and note player (plain C, no ESP-IDF).
 *
 * Sound: two oscillators -> resonant low-pass filter -> amplifier, with an ADSR envelope
 * (also moving the filter) and an LFO on pitch, filter or volume. 8 voices, mono output.
 * An instrument is a pf_instr_t; its "knobs" are listed in PF_SYNTH_PARAMS, so screens and
 * files handle them generically. Files: "key = value" lines (pf_instr_load / pf_instr_save).
 *
 * Music (pf_synth_play), tokens separated by spaces or "|":
 *   C4 D#4 Eb5        a note (the octave can be left out: the last one is used; start: 4)
 *   C4:2  E:1/2  G:.5 its length in beats (left out: the last length; start: 1)
 *   C4+E4+G4:2        a chord
 *   R:1  (or -:1)     a rest
 *   T140              tempo, beats per minute (start: 120)
 *   V80               loudness, % (start: 100)
 *   @bass             a built-in instrument by name
 *   # ...             a comment to the end of the line
 *
 * Threads: note_on / note_off / play / set_instr may be called from another task than
 * pf_synth_render: they go through a small queue the renderer reads.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define PF_SYNTH_RATE    22050
#define PF_SYNTH_VOICES  8

enum { PF_WAVE_SINE, PF_WAVE_TRIANGLE, PF_WAVE_SAW, PF_WAVE_SQUARE, PF_WAVE_PULSE, PF_WAVE_NOISE, PF_WAVE_N };
enum { PF_LFO_OFF, PF_LFO_PITCH, PF_LFO_FILTER, PF_LFO_VOLUME, PF_LFO_N };

typedef struct {
    char name[24];
    float wave1, wave2;             /* PF_WAVE_* (floats, so every knob is the same type) */
    float mix;                      /* oscillator 2 level, 0..1 */
    float semi2;                    /* oscillator 2 pitch, semitones -24..24 */
    float detune;                   /* oscillator 2 fine pitch, cents -50..50 */
    float attack, decay, sustain, release;      /* seconds, seconds, level 0..1, seconds */
    float cutoff;                   /* filter, Hz */
    float resonance;                /* 0..1 */
    float env_amt;                  /* how far the envelope opens the filter, octaves 0..6 */
    float lfo_target;               /* PF_LFO_* */
    float lfo_rate;                 /* Hz */
    float lfo_depth;                /* 0..1 */
    float gain;                     /* 0..1 */
} pf_instr_t;

typedef struct {
    const char *key;                /* in files and set("key", v) */
    const char *label;              /* on the screen (8 characters at most) */
    uint16_t offset;                /* of the float in pf_instr_t */
    float min, max, step;
    const char *const *names;       /* a choice (waves, LFO target) instead of a number */
    const char *unit;
} pf_synth_param_t;

extern const pf_synth_param_t PF_SYNTH_PARAMS[];
extern const int PF_SYNTH_NPARAMS;
extern const pf_instr_t PF_SYNTH_PRESETS[];
extern const int PF_SYNTH_NPRESETS;

/** A built-in instrument by name (any case, spaces and dots ignored: "epiano" = "E.Piano"). */
const pf_instr_t *pf_synth_preset(const char *name);
/** The value of a knob, written for the screen ("440 Hz", "saw", "0.25 s"). */
void pf_synth_param_text(const pf_synth_param_t *p, const pf_instr_t *in, char *out, size_t n);
float *pf_synth_param_ptr(const pf_synth_param_t *p, pf_instr_t *in);
/** Set a knob by key; false if there is no such knob. The value is clamped. */
bool pf_instr_set(pf_instr_t *in, const char *key, float v);
/** "key = value" lines; unknown keys are skipped. false if the file can't be read. */
bool pf_instr_load(pf_instr_t *in, const char *path);
bool pf_instr_save(const pf_instr_t *in, const char *path);

typedef struct pf_synth pf_synth_t;

pf_synth_t *pf_synth_new(void);
void pf_synth_free(pf_synth_t *s);
void pf_synth_set_instr(pf_synth_t *s, const pf_instr_t *in);
/** MIDI note numbers (60 = C4), velocity 0..1. */
void pf_synth_note_on(pf_synth_t *s, int note, float vel);
void pf_synth_note_off(pf_synth_t *s, int note);
/** Silence: stop the music and every note (with a short release). */
void pf_synth_stop(pf_synth_t *s);
/** Start playing music (replaces what is playing). false with err filled if it can't be read. */
bool pf_synth_play(pf_synth_t *s, const char *music, char *err, size_t errlen);
/** Music still playing, or notes still sounding. */
bool pf_synth_busy(const pf_synth_t *s);
/** n samples of sound. */
void pf_synth_render(pf_synth_t *s, int16_t *out, int n);

/** Notes sounding now (bit n of bits[n / 8] = MIDI note n), for a keyboard on the screen. */
void pf_synth_notes(const pf_synth_t *s, uint8_t bits[16]);

/* A recording -> music text. Times in ms from any start; every note on should have its off
 * (a missing off ends with the recording). Starts snap to 1/16 notes at bpm; notes that start
 * together are a chord; a gap becomes a rest. Returns the length written, -1 if out is too small. */
typedef struct {
    uint32_t ms;
    uint8_t note;
    uint8_t on;
} pf_synth_rec_t;
int pf_synth_notation(const pf_synth_rec_t *ev, int n, int bpm, char *out, size_t outlen);

/** Note name -> MIDI number ("C#4" -> 61), -1 if it isn't one. */
int pf_synth_note_num(const char *name);
/** MIDI number -> "C#4". */
void pf_synth_note_name(int note, char *out, size_t n);

#ifdef __cplusplus
}
#endif
