/*
 * Music files to 16-bit stereo samples: MP3 (minimp3) and WAV (PCM, 8 or 16 bit,
 * mono or stereo). Plain C, no ESP-IDF: tested on the host too.
 */
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef struct music_dec music_dec_t;

/** Open a file; NULL with a reason in err (short, for the screen). Light on stack: it reads
 *  headers only. mdec_read / mdec_seek_ms decode, and need ~17 KB of stack for an MP3. */
music_dec_t *mdec_open(const char *path, char *err, size_t n);
void mdec_close(music_dec_t *d);
/** Up to max frames of interleaved stereo (L, R); 0 at the end, < 0 on a read error. */
int mdec_read(music_dec_t *d, int16_t *lr, int max);
int mdec_rate(const music_dec_t *d);
int mdec_channels(const music_dec_t *d);       /* in the file */
int mdec_kbps(const music_dec_t *d);           /* MP3: average so far; WAV: exact */
bool mdec_is_mp3(const music_dec_t *d);
/** Where it is and how long it is, in ms (an MP3's length is estimated from its bitrate). */
uint32_t mdec_pos_ms(const music_dec_t *d);
uint32_t mdec_len_ms(const music_dec_t *d);
/** Jump to ms (clamped to the file). */
void mdec_seek_ms(music_dec_t *d, uint32_t ms);
