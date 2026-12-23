/* MP3 / WAV decoding for the Music app: see music_dec.h */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include "minimp3.h"
#include "minimp3_probe.h"
#include "music_dec.h"

#define IN_SIZE 6144                 /* MP3 input: a few frames (the largest is 1441 bytes) */

struct music_dec {
    FILE *f;
    bool mp3;
    int rate, ch, bits;              /* bits: WAV only */
    long data_start, data_end;       /* the audio bytes in the file */
    long pos;                        /* next byte to read from the file */
    /* MP3 */
    mp3dec_t dec;
    uint8_t in[IN_SIZE];
    int in_len, in_off;
    int16_t pcm[MINIMP3_MAX_SAMPLES_PER_FRAME];
    int pcm_len, pcm_off;            /* frames */
    int first_kbps;
    /* position */
    uint64_t frames_out;             /* since base_ms */
    uint32_t base_ms;
    uint64_t bytes_used, frames_used;   /* MP3: for the average bitrate */
};

static uint32_t le32(const uint8_t *p) { return p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24; }
static uint16_t le16(const uint8_t *p) { return (uint16_t)(p[0] | p[1] << 8); }

static bool open_wav(music_dec_t *d, char *err, size_t n)
{
    uint8_t h[12];
    if (fread(h, 1, 12, d->f) != 12 || memcmp(h, "RIFF", 4) || memcmp(h + 8, "WAVE", 4)) {
        snprintf(err, n, "Not a WAV file");
        return false;
    }
    bool fmt = false;
    while (1) {
        uint8_t c[8];
        if (fread(c, 1, 8, d->f) != 8) {
            snprintf(err, n, fmt ? "WAV: no sound data" : "WAV: no format");
            return false;
        }
        uint32_t len = le32(c + 4);
        long at = ftell(d->f);
        if (!memcmp(c, "fmt ", 4)) {
            uint8_t b[40] = {0};
            if (fread(b, 1, len < 40 ? len : 40, d->f) < 16) {
                snprintf(err, n, "WAV: bad format");
                return false;
            }
            uint16_t tag = le16(b);
            if (tag == 0xFFFE && len >= 26) {
                tag = le16(b + 24);          /* WAVE_FORMAT_EXTENSIBLE: the sub-format */
            }
            d->ch = le16(b + 2);
            d->rate = (int)le32(b + 4);
            d->bits = le16(b + 14);
            if (tag != 1 || (d->bits != 8 && d->bits != 16) || d->ch < 1 || d->ch > 2) {
                snprintf(err, n, "WAV: only PCM 8/16-bit");
                return false;
            }
            fmt = true;
        } else if (!memcmp(c, "data", 4) && fmt) {
            d->data_start = at;
            d->data_end = at + (long)len;
            fseek(d->f, 0, SEEK_END);
            long size = ftell(d->f);
            if (d->data_end > size || len == 0xFFFFFFFF) {
                d->data_end = size;          /* cut short, or written while recording */
            }
            d->pos = d->data_start;
            fseek(d->f, d->pos, SEEK_SET);
            return true;
        }
        fseek(d->f, at + (long)len + (len & 1), SEEK_SET);
    }
}

/* ---------- MP3 ---------- */

static void mp3_fill(music_dec_t *d)
{
    if (d->in_off > 0) {
        memmove(d->in, d->in + d->in_off, (size_t)(d->in_len - d->in_off));
        d->in_len -= d->in_off;
        d->in_off = 0;
    }
    long want = IN_SIZE - d->in_len;
    if (want > d->data_end - d->pos) {
        want = d->data_end - d->pos;
    }
    if (want > 0) {
        size_t got = fread(d->in + d->in_len, 1, (size_t)want, d->f);
        d->in_len += (int)got;
        d->pos += (long)got;
    }
}

/* the next frame into d->pcm; false at the end */
static bool mp3_next(music_dec_t *d)
{
    while (1) {
        if (d->in_len - d->in_off < 2048 && d->pos < d->data_end) {
            mp3_fill(d);
        }
        int avail = d->in_len - d->in_off;
        if (avail <= 0) {
            return false;
        }
        mp3dec_frame_info_t info;
        int s = mp3dec_decode_frame(&d->dec, d->in + d->in_off, avail, d->pcm, &info);
        if (info.frame_bytes == 0) {
            if (d->pos >= d->data_end) {
                return false;                /* nothing more that decodes */
            }
            d->in_off = d->in_len;           /* no frame in all of it: skip and read on */
            continue;
        }
        d->in_off += info.frame_bytes;
        if (s <= 0) {
            continue;                        /* junk, or the decoder warming up */
        }
        if (!d->rate) {
            d->rate = info.hz;
            d->ch = info.channels;
            d->first_kbps = info.bitrate_kbps;
        }
        d->bytes_used += (uint64_t)info.frame_bytes;
        d->frames_used += (uint64_t)s;
        if (info.channels == 1) {            /* to stereo, in place from the end */
            for (int i = s - 1; i >= 0; i--) {
                d->pcm[2 * i + 1] = d->pcm[2 * i] = d->pcm[i];
            }
        }
        d->pcm_len = s;
        d->pcm_off = 0;
        return true;
    }
}

/* bytes a second: the average so far once there is enough, else the first frame's */
static double mp3_byterate(const music_dec_t *d)
{
    if (d->frames_used > (uint64_t)d->rate * 2 && d->rate) {
        return (double)d->bytes_used * d->rate / (double)d->frames_used;
    }
    return d->first_kbps > 0 ? d->first_kbps * 125.0 : 16000.0;
}

static bool open_mp3(music_dec_t *d, char *err, size_t n)
{
    fseek(d->f, 0, SEEK_END);
    long size = ftell(d->f);
    uint8_t h[10];
    fseek(d->f, 0, SEEK_SET);
    d->data_start = 0;
    while (fread(h, 1, 10, d->f) == 10 && !memcmp(h, "ID3", 3)) {
        /* ID3v2 tag (cover art and all): skip it */
        long tag = ((long)(h[6] & 0x7F) << 21 | (h[7] & 0x7F) << 14 | (h[8] & 0x7F) << 7 | (h[9] & 0x7F)) + 10;
        if (h[5] & 0x10) {
            tag += 10;                       /* footer */
        }
        d->data_start += tag;
        fseek(d->f, d->data_start, SEEK_SET);
    }
    d->data_end = size;
    if (size >= 128) {
        fseek(d->f, size - 128, SEEK_SET);
        if (fread(h, 1, 3, d->f) == 3 && !memcmp(h, "TAG", 3)) {
            d->data_end = size - 128;        /* ID3v1 at the end */
        }
    }
    d->pos = d->data_start;
    fseek(d->f, d->pos, SEEK_SET);
    mp3dec_init(&d->dec);
    /* the first frame's header only: decoding needs ~16 KB of stack, and this may run in
     * the UI task (8 KB); the first decode is in the reading task */
    for (int tries = 0; tries < 16; tries++) {
        mp3_fill(d);
        int at = mp3_probe(d->in, d->in_len, &d->rate, &d->ch, &d->first_kbps);
        if (at >= 0) {
            d->in_off = at;
            return true;
        }
        if (d->pos >= d->data_end) {
            break;
        }
        d->in_off = d->in_len > 3 ? d->in_len - 3 : 0;   /* keep a split header's start */
    }
    snprintf(err, n, "MP3: no sound found");
    return false;
}

/* ---------- API ---------- */

music_dec_t *mdec_open(const char *path, char *err, size_t n)
{
    music_dec_t *d = calloc(1, sizeof(*d));
    if (!d) {
        snprintf(err, n, "Not enough memory");
        return NULL;
    }
    d->f = fopen(path, "rb");
    if (!d->f) {
        snprintf(err, n, "Can't open the file");
        free(d);
        return NULL;
    }
    const char *e = strrchr(path, '.');
    d->mp3 = e && !strcasecmp(e, ".mp3");
    bool ok = d->mp3 ? open_mp3(d, err, n) : open_wav(d, err, n);
    if (ok && (d->rate < 8000 || d->rate > 48000)) {
        snprintf(err, n, "%d Hz is not supported", d->rate);
        ok = false;
    }
    if (!ok) {
        mdec_close(d);
        return NULL;
    }
    return d;
}

void mdec_close(music_dec_t *d)
{
    if (d) {
        if (d->f) {
            fclose(d->f);
        }
        free(d);
    }
}

int mdec_read(music_dec_t *d, int16_t *lr, int max)
{
    int done = 0;
    if (d->mp3) {
        while (done < max) {
            if (d->pcm_off >= d->pcm_len && !mp3_next(d)) {
                break;
            }
            int k = d->pcm_len - d->pcm_off;
            if (k > max - done) {
                k = max - done;
            }
            memcpy(lr + 2 * done, d->pcm + 2 * d->pcm_off, (size_t)k * 2 * sizeof(int16_t));
            d->pcm_off += k;
            done += k;
        }
    } else {
        int fb = d->ch * d->bits / 8;        /* bytes a frame */
        uint8_t buf[512];
        while (done < max && d->pos + fb <= d->data_end) {
            int k = max - done;
            if (k > (int)sizeof(buf) / fb) {
                k = (int)sizeof(buf) / fb;
            }
            if (k > (d->data_end - d->pos) / fb) {
                k = (int)((d->data_end - d->pos) / fb);
            }
            size_t got = fread(buf, (size_t)fb, (size_t)k, d->f);
            if (got == 0) {
                if (ferror(d->f)) {
                    return done ? done : -1;
                }
                break;
            }
            d->pos += (long)got * fb;
            for (size_t i = 0; i < got; i++) {
                int16_t l, r;
                if (d->bits == 16) {
                    l = (int16_t)le16(buf + i * fb);
                    r = d->ch == 2 ? (int16_t)le16(buf + i * fb + 2) : l;
                } else {
                    l = (int16_t)((buf[i * fb] - 128) * 256);
                    r = d->ch == 2 ? (int16_t)((buf[i * fb + 1] - 128) * 256) : l;
                }
                lr[2 * (done + i)] = l;
                lr[2 * (done + i) + 1] = r;
            }
            done += (int)got;
        }
    }
    d->frames_out += (uint64_t)done;
    return done;
}

int mdec_rate(const music_dec_t *d) { return d->rate; }
int mdec_channels(const music_dec_t *d) { return d->ch; }
bool mdec_is_mp3(const music_dec_t *d) { return d->mp3; }

int mdec_kbps(const music_dec_t *d)
{
    return d->mp3 ? (int)(mp3_byterate(d) / 125.0 + 0.5) : d->rate * d->ch * d->bits / 1000;
}

uint32_t mdec_pos_ms(const music_dec_t *d)
{
    return d->base_ms + (uint32_t)(d->frames_out * 1000 / (uint64_t)d->rate);
}

uint32_t mdec_len_ms(const music_dec_t *d)
{
    double bytes = (double)(d->data_end - d->data_start);
    if (d->mp3) {
        return (uint32_t)(bytes * 1000.0 / mp3_byterate(d));
    }
    return (uint32_t)(bytes / (d->ch * d->bits / 8) * 1000.0 / d->rate);
}

void mdec_seek_ms(music_dec_t *d, uint32_t ms)
{
    uint32_t len = mdec_len_ms(d);
    if (ms > len) {
        ms = len;
    }
    if (d->mp3) {
        long at = d->data_start + (long)(ms / 1000.0 * mp3_byterate(d));
        d->pos = at < d->data_end ? at : d->data_end;
        fseek(d->f, d->pos, SEEK_SET);
        d->in_len = d->in_off = 0;
        d->pcm_len = d->pcm_off = 0;
        mp3dec_init(&d->dec);                 /* finds the next frame by itself */
    } else {
        int fb = d->ch * d->bits / 8;
        long frame = (long)((uint64_t)ms * (uint64_t)d->rate / 1000);
        d->pos = d->data_start + frame * fb;
        if (d->pos > d->data_end) {
            d->pos = d->data_end;
        }
        fseek(d->f, d->pos, SEEK_SET);
    }
    d->base_ms = ms;
    d->frames_out = 0;
}
