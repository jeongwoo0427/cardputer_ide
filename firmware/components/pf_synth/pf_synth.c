/*
 * pf_synth: see pf_synth.h. Plain C: it also builds on a computer for tests.
 */
#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "pf_synth.h"

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

#define FS       ((float)PF_SYNTH_RATE)
#define BLOCK    32                 /* samples between envelope-to-filter and LFO updates */
#define QSIZE    64

/* ---------- knobs and presets ---------- */

static const char *const WAVE_NAMES[] = {"sine", "triangle", "saw", "square", "pulse", "noise", NULL};
static const char *const LFO_NAMES[] = {"off", "pitch", "filter", "volume", NULL};

#define OFF(f) (uint16_t) offsetof(pf_instr_t, f)
const pf_synth_param_t PF_SYNTH_PARAMS[] = {
    {"wave1", "Wave 1", OFF(wave1), 0, PF_WAVE_N - 1, 1, WAVE_NAMES, ""},
    {"wave2", "Wave 2", OFF(wave2), 0, PF_WAVE_N - 1, 1, WAVE_NAMES, ""},
    {"mix", "Mix 2", OFF(mix), 0, 1, 0.05f, NULL, ""},
    {"semi2", "Pitch 2", OFF(semi2), -24, 24, 1, NULL, "st"},
    {"detune", "Detune", OFF(detune), -50, 50, 1, NULL, "ct"},
    {"attack", "Attack", OFF(attack), 0.001f, 4, 0, NULL, "s"},
    {"decay", "Decay", OFF(decay), 0.01f, 6, 0, NULL, "s"},
    {"sustain", "Sustain", OFF(sustain), 0, 1, 0.05f, NULL, ""},
    {"release", "Release", OFF(release), 0.01f, 6, 0, NULL, "s"},
    {"cutoff", "Cutoff", OFF(cutoff), 50, 10000, 0, NULL, "Hz"},
    {"resonance", "Reso", OFF(resonance), 0, 1, 0.05f, NULL, ""},
    {"env_amt", "Env>Filt", OFF(env_amt), 0, 6, 0.25f, NULL, "oct"},
    {"lfo_target", "LFO to", OFF(lfo_target), 0, PF_LFO_N - 1, 1, LFO_NAMES, ""},
    {"lfo_rate", "LFO rate", OFF(lfo_rate), 0.1f, 20, 0, NULL, "Hz"},
    {"lfo_depth", "LFO amt", OFF(lfo_depth), 0, 1, 0.05f, NULL, ""},
    {"gain", "Volume", OFF(gain), 0, 1, 0.05f, NULL, ""},
};
const int PF_SYNTH_NPARAMS = sizeof(PF_SYNTH_PARAMS) / sizeof(PF_SYNTH_PARAMS[0]);

/*              name      w1 w2  mix  semi det  att    dec  sus  rel   cut  res  env  lfo rate depth gain */
#define P(n, w1, w2, mx, st, dt, a, d, s, r, c, q, e, lt, lr, ld, g) \
    {n, w1, w2, mx, st, dt, a, d, s, r, c, q, e, lt, lr, ld, g}
const pf_instr_t PF_SYNTH_PRESETS[] = {
    P("E.Piano", PF_WAVE_SINE, PF_WAVE_SINE, 0.35f, 12, 3, 0.003f, 1.6f, 0.0f, 0.35f, 3500, 0.1f, 1.5f, PF_LFO_VOLUME, 4.5f, 0.15f, 0.8f),
    P("Organ", PF_WAVE_SINE, PF_WAVE_SINE, 0.5f, 12, 0, 0.01f, 0.1f, 1.0f, 0.08f, 6000, 0.0f, 0.0f, PF_LFO_PITCH, 6.0f, 0.05f, 0.6f),
    P("Bass", PF_WAVE_SAW, PF_WAVE_SQUARE, 0.4f, -12, 0, 0.003f, 0.35f, 0.6f, 0.12f, 450, 0.45f, 2.5f, PF_LFO_OFF, 1.0f, 0.0f, 0.8f),
    P("Lead", PF_WAVE_SAW, PF_WAVE_SAW, 0.6f, 0, 12, 0.01f, 0.3f, 0.75f, 0.2f, 1800, 0.35f, 1.5f, PF_LFO_PITCH, 5.5f, 0.12f, 0.6f),
    P("Pad", PF_WAVE_SAW, PF_WAVE_TRIANGLE, 0.7f, 7, 9, 0.9f, 1.5f, 0.8f, 1.8f, 1200, 0.15f, 1.0f, PF_LFO_FILTER, 0.4f, 0.35f, 0.55f),
    P("Pluck", PF_WAVE_SQUARE, PF_WAVE_SAW, 0.3f, 0, 5, 0.002f, 0.28f, 0.0f, 0.15f, 700, 0.3f, 4.0f, PF_LFO_OFF, 1.0f, 0.0f, 0.8f),
    P("Bell", PF_WAVE_SINE, PF_WAVE_SINE, 0.6f, 19, 0, 0.002f, 2.5f, 0.0f, 1.2f, 8000, 0.0f, 0.0f, PF_LFO_OFF, 1.0f, 0.0f, 0.7f),
    P("Chip", PF_WAVE_PULSE, PF_WAVE_SQUARE, 0.0f, 12, 0, 0.001f, 0.1f, 0.7f, 0.05f, 10000, 0.0f, 0.0f, PF_LFO_PITCH, 7.0f, 0.0f, 0.5f),
    P("Strings", PF_WAVE_SAW, PF_WAVE_SAW, 0.8f, 0, 14, 0.35f, 0.8f, 0.85f, 0.7f, 2400, 0.1f, 0.5f, PF_LFO_PITCH, 5.0f, 0.06f, 0.55f),
    P("Brass", PF_WAVE_SAW, PF_WAVE_SQUARE, 0.35f, 0, 6, 0.06f, 0.5f, 0.7f, 0.2f, 900, 0.25f, 2.0f, PF_LFO_OFF, 1.0f, 0.0f, 0.65f),
};
const int PF_SYNTH_NPRESETS = sizeof(PF_SYNTH_PRESETS) / sizeof(PF_SYNTH_PRESETS[0]);

static void norm_name(const char *in, char *out, size_t n)
{
    size_t o = 0;
    for (; *in && o + 1 < n; in++) {
        if (isalnum((unsigned char)*in)) {
            out[o++] = (char)tolower((unsigned char)*in);
        }
    }
    out[o] = 0;
}

const pf_instr_t *pf_synth_preset(const char *name)
{
    char a[32], b[32];
    norm_name(name, a, sizeof(a));
    for (int i = 0; i < PF_SYNTH_NPRESETS; i++) {
        norm_name(PF_SYNTH_PRESETS[i].name, b, sizeof(b));
        if (!strcmp(a, b)) {
            return &PF_SYNTH_PRESETS[i];
        }
    }
    return NULL;
}

float *pf_synth_param_ptr(const pf_synth_param_t *p, pf_instr_t *in)
{
    return (float *)((char *)in + p->offset);
}

void pf_synth_param_text(const pf_synth_param_t *p, const pf_instr_t *in, char *out, size_t n)
{
    float v = *pf_synth_param_ptr(p, (pf_instr_t *)in);
    if (p->names) {
        snprintf(out, n, "%s", p->names[(int)(v + 0.5f)]);
    } else if (!strcmp(p->unit, "s")) {
        snprintf(out, n, v < 1 ? "%.0f ms" : "%.2f s", v < 1 ? v * 1000 : v);
    } else if (!strcmp(p->unit, "Hz")) {
        snprintf(out, n, v >= 1000 ? "%.1fk" : v >= 10 ? "%.0f" : "%.1f", v >= 1000 ? v / 1000 : v);
    } else if (p->step >= 1) {
        snprintf(out, n, "%+.0f%s", v, p->unit);
    } else if (!strcmp(p->unit, "oct")) {
        snprintf(out, n, "%.2f", v);
    } else {
        snprintf(out, n, "%.0f%%", v * 100);
    }
}

bool pf_instr_set(pf_instr_t *in, const char *key, float v)
{
    for (int i = 0; i < PF_SYNTH_NPARAMS; i++) {
        const pf_synth_param_t *p = &PF_SYNTH_PARAMS[i];
        if (!strcmp(p->key, key)) {
            v = v < p->min ? p->min : v > p->max ? p->max : v;
            if (p->names) {
                v = floorf(v + 0.5f);
            }
            *pf_synth_param_ptr(p, in) = v;
            return true;
        }
    }
    return false;
}

bool pf_instr_load(pf_instr_t *in, const char *path)
{
    FILE *f = fopen(path, "r");
    if (!f) {
        return false;
    }
    char line[96];
    while (fgets(line, sizeof(line), f)) {
        char key[24], val[40];
        if (line[0] == '#' || sscanf(line, " %23[a-z_0-9] = %39[^\r\n]", key, val) != 2) {
            continue;
        }
        if (!strcmp(key, "name")) {
            snprintf(in->name, sizeof(in->name), "%.23s", val);
            continue;
        }
        for (int i = 0; i < PF_SYNTH_NPARAMS; i++) {
            const pf_synth_param_t *p = &PF_SYNTH_PARAMS[i];
            if (strcmp(p->key, key)) {
                continue;
            }
            float v = strtof(val, NULL);
            for (int k = 0; p->names && p->names[k]; k++) {
                if (!strcmp(p->names[k], val)) {
                    v = k;
                }
            }
            pf_instr_set(in, key, v);
        }
    }
    fclose(f);
    return true;
}

bool pf_instr_save(const pf_instr_t *in, const char *path)
{
    FILE *f = fopen(path, "w");
    if (!f) {
        return false;
    }
    fprintf(f, "# CardputerIDE Synth instrument\nname = %s\n", in->name);
    for (int i = 0; i < PF_SYNTH_NPARAMS; i++) {
        const pf_synth_param_t *p = &PF_SYNTH_PARAMS[i];
        float v = *pf_synth_param_ptr(p, (pf_instr_t *)in);
        if (p->names) {
            fprintf(f, "%s = %s\n", p->key, p->names[(int)(v + 0.5f)]);
        } else {
            fprintf(f, "%s = %g\n", p->key, v);
        }
    }
    bool ok = !ferror(f);
    return fclose(f) == 0 && ok;
}

/* ---------- notes ---------- */

int pf_synth_note_num(const char *s)
{
    static const int SEMI[] = {9, 11, 0, 2, 4, 5, 7};          /* A B C D E F G */
    char c = (char)toupper((unsigned char)s[0]);
    if (c < 'A' || c > 'G') {
        return -1;
    }
    int n = SEMI[c - 'A'], i = 1;
    if (s[i] == '#') {
        n++, i++;
    } else if (s[i] == 'b') {
        n--, i++;
    }
    if (!isdigit((unsigned char)s[i])) {
        return -1;
    }
    int oct = s[i] - '0';
    if (s[i + 1]) {
        return -1;
    }
    int m = (oct + 1) * 12 + n;
    return m < 0 || m > 127 ? -1 : m;
}

void pf_synth_note_name(int note, char *out, size_t n)
{
    static const char *const NM[] = {"C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"};
    snprintf(out, n, "%s%d", NM[((note % 12) + 12) % 12], note / 12 - 1);
}

/* ---------- the engine ---------- */

enum { EV_ON, EV_OFF, EV_INSTR, EV_END };
typedef struct {
    uint32_t t;                     /* samples from the start */
    uint8_t type, note, vel, preset;
} ev_t;

typedef struct {
    ev_t *ev;
    int n;
} seq_t;

enum { C_ON, C_OFF, C_STOP, C_SEQ, C_INSTR };
typedef struct {
    uint8_t type, note;
    float vel;
    void *ptr;
} cmd_t;

enum { ENV_OFF, ENV_ATTACK, ENV_DECAY, ENV_RELEASE };
typedef struct {
    int note;
    bool from_seq;
    int stage;
    float level, vel;
    float ph1, ph2;
    float ic1, ic2;                 /* filter state */
    uint32_t age;
} voice_t;

struct pf_synth {
    pf_instr_t in;
    voice_t v[PF_SYNTH_VOICES];
    cmd_t q[QSIZE];
    int qhead, qtail;               /* written by the caller / by the renderer */
    seq_t *seq;
    uint32_t seq_t, seq_i;
    volatile bool seq_on;
    volatile int sounding;
    uint8_t notes[16];              /* sounding, for the screen */
    float lfo_ph;
    uint32_t noise, clock;
};

static float sine_tab[257];

static void tables(void)
{
    if (sine_tab[64] != 0) {
        return;
    }
    for (int i = 0; i <= 256; i++) {
        sine_tab[i] = sinf(2.0f * (float)M_PI * i / 256);
    }
}

pf_synth_t *pf_synth_new(void)
{
    tables();
    pf_synth_t *s = calloc(1, sizeof(*s));
    if (s) {
        s->in = PF_SYNTH_PRESETS[0];
        s->noise = 0x12345678;
    }
    return s;
}

static void seq_free(seq_t *q)
{
    if (q) {
        free(q->ev);
        free(q);
    }
}

void pf_synth_free(pf_synth_t *s)
{
    if (!s) {
        return;
    }
    /* commands still queued may own memory */
    while (s->qtail != s->qhead) {
        cmd_t *c = &s->q[s->qtail];
        if (c->type == C_SEQ) {
            seq_free(c->ptr);
        } else if (c->type == C_INSTR) {
            free(c->ptr);
        }
        s->qtail = (s->qtail + 1) % QSIZE;
    }
    seq_free(s->seq);
    free(s);
}

static bool push(pf_synth_t *s, cmd_t c)
{
    int h = __atomic_load_n(&s->qhead, __ATOMIC_RELAXED);
    int next = (h + 1) % QSIZE;
    if (next == __atomic_load_n(&s->qtail, __ATOMIC_ACQUIRE)) {
        return false;                       /* full */
    }
    s->q[h] = c;
    __atomic_store_n(&s->qhead, next, __ATOMIC_RELEASE);
    return true;
}

void pf_synth_set_instr(pf_synth_t *s, const pf_instr_t *in)
{
    pf_instr_t *copy = malloc(sizeof(*copy));
    if (!copy) {
        return;
    }
    *copy = *in;
    if (!push(s, (cmd_t){.type = C_INSTR, .ptr = copy})) {
        free(copy);
    }
}

void pf_synth_note_on(pf_synth_t *s, int note, float vel)
{
    if (note >= 0 && note < 128) {
        push(s, (cmd_t){.type = C_ON, .note = (uint8_t)note, .vel = vel < 0 ? 0 : vel > 1 ? 1 : vel});
    }
}

void pf_synth_note_off(pf_synth_t *s, int note)
{
    if (note >= 0 && note < 128) {
        push(s, (cmd_t){.type = C_OFF, .note = (uint8_t)note});
    }
}

void pf_synth_stop(pf_synth_t *s)
{
    push(s, (cmd_t){.type = C_STOP});
}

bool pf_synth_busy(const pf_synth_t *s)
{
    return s->seq_on || s->sounding || s->qhead != s->qtail;
}

static void voice_on(pf_synth_t *s, int note, float vel, bool from_seq)
{
    voice_t *best = NULL;
    for (int i = 0; i < PF_SYNTH_VOICES; i++) {         /* the same note again: that voice */
        if (s->v[i].stage != ENV_OFF && s->v[i].note == note) {
            best = &s->v[i];
            break;
        }
    }
    for (int i = 0; !best && i < PF_SYNTH_VOICES; i++) {
        if (s->v[i].stage == ENV_OFF) {
            best = &s->v[i];
        }
    }
    if (!best) {                                         /* steal: released first, then the oldest */
        for (int i = 0; i < PF_SYNTH_VOICES; i++) {
            voice_t *v = &s->v[i];
            if (!best || (v->stage == ENV_RELEASE) > (best->stage == ENV_RELEASE) ||
                ((v->stage == ENV_RELEASE) == (best->stage == ENV_RELEASE) && v->age < best->age)) {
                best = v;
            }
        }
    }
    if (best->stage == ENV_OFF || best->note != note) {
        best->ph1 = best->ph2 = 0;
        best->ic1 = best->ic2 = 0;
    }
    best->note = note;
    best->vel = vel;
    best->from_seq = from_seq;
    best->stage = ENV_ATTACK;
    best->age = ++s->clock;
}

static void voice_off(pf_synth_t *s, int note, bool from_seq)
{
    for (int i = 0; i < PF_SYNTH_VOICES; i++) {
        voice_t *v = &s->v[i];
        if (v->stage != ENV_OFF && v->stage != ENV_RELEASE && v->note == note && v->from_seq == from_seq) {
            v->stage = ENV_RELEASE;
        }
    }
}

static void commands(pf_synth_t *s)
{
    int h = __atomic_load_n(&s->qhead, __ATOMIC_ACQUIRE);
    while (s->qtail != h) {
        cmd_t c = s->q[s->qtail];
        __atomic_store_n(&s->qtail, (s->qtail + 1) % QSIZE, __ATOMIC_RELEASE);
        switch (c.type) {
        case C_ON:
            voice_on(s, c.note, c.vel, false);
            break;
        case C_OFF:
            voice_off(s, c.note, false);
            break;
        case C_STOP:
            seq_free(s->seq);
            s->seq = NULL;
            s->seq_on = false;
            for (int i = 0; i < PF_SYNTH_VOICES; i++) {
                if (s->v[i].stage != ENV_OFF) {
                    s->v[i].stage = ENV_RELEASE;
                }
            }
            break;
        case C_SEQ:
            seq_free(s->seq);
            for (int i = 0; i < PF_SYNTH_VOICES; i++) {
                if (s->v[i].from_seq && s->v[i].stage != ENV_OFF) {
                    s->v[i].stage = ENV_RELEASE;
                }
            }
            s->seq = c.ptr;
            s->seq_t = s->seq_i = 0;
            s->seq_on = true;
            break;
        case C_INSTR:
            s->in = *(pf_instr_t *)c.ptr;
            free(c.ptr);
            break;
        }
    }
}

static void seq_events(pf_synth_t *s, uint32_t upto)
{
    while (s->seq && s->seq_i < (uint32_t)s->seq->n && s->seq->ev[s->seq_i].t <= upto) {
        const ev_t *e = &s->seq->ev[s->seq_i++];
        switch (e->type) {
        case EV_ON:
            voice_on(s, e->note, e->vel / 127.0f, true);
            break;
        case EV_OFF:
            voice_off(s, e->note, true);
            break;
        case EV_INSTR:
            s->in = PF_SYNTH_PRESETS[e->preset];
            break;
        case EV_END:
            seq_free(s->seq);
            s->seq = NULL;
            s->seq_on = false;
            return;
        }
    }
}

static inline float blep(float t, float dt)
{
    if (t < dt) {
        t /= dt;
        return t + t - t * t - 1.0f;
    }
    if (t > 1.0f - dt) {
        t = (t - 1.0f) / dt;
        return t * t + t + t + 1.0f;
    }
    return 0;
}

static inline float osc(pf_synth_t *s, int wave, float ph, float dt)
{
    switch (wave) {
    case PF_WAVE_SINE: {
        float x = ph * 256;
        int i = (int)x;
        return sine_tab[i] + (sine_tab[i + 1] - sine_tab[i]) * (x - i);
    }
    case PF_WAVE_TRIANGLE:
        return 4.0f * fabsf(ph - 0.5f) - 1.0f;
    case PF_WAVE_SAW:
        return 2.0f * ph - 1.0f - blep(ph, dt);
    case PF_WAVE_SQUARE: {
        float p2 = ph + 0.5f;
        p2 -= p2 >= 1.0f;
        return (ph < 0.5f ? 1.0f : -1.0f) + blep(ph, dt) - blep(p2, dt);
    }
    case PF_WAVE_PULSE: {
        float p2 = ph + 0.75f;
        p2 -= p2 >= 1.0f;
        return (ph < 0.25f ? 1.0f : -1.0f) + blep(ph, dt) - blep(p2, dt) + 0.5f;
    }
    default:
        s->noise ^= s->noise << 13;
        s->noise ^= s->noise >> 17;
        s->noise ^= s->noise << 5;
        return (int32_t)s->noise / 2147483648.0f;
    }
}

static inline float soft_clip(float x)
{
    if (x > 3) {
        return 1;
    }
    if (x < -3) {
        return -1;
    }
    return x * (27 + x * x) / (27 + 9 * x * x);
}

void pf_synth_render(pf_synth_t *s, int16_t *out, int n)
{
    commands(s);
    const pf_instr_t *in = &s->in;
    int w1 = (int)(in->wave1 + 0.5f), w2 = (int)(in->wave2 + 0.5f), lt = (int)(in->lfo_target + 0.5f);
    float att = 1.0f / (in->attack * FS + 1);
    float kd = 1.0f - expf(-4.0f / (in->decay * FS + 1));
    float kr = 1.0f - expf(-4.0f / (in->release * FS + 1));
    float ratio2 = powf(2.0f, (in->semi2 + in->detune / 100.0f) / 12.0f);
    float k = 2.0f - 1.95f * in->resonance;
    float mixn = 1.0f / (1.0f + in->mix);

    for (int done = 0; done < n;) {
        int len = n - done < BLOCK ? n - done : BLOCK;
        if (s->seq_on) {
            seq_events(s, s->seq_t);
        }
        /* the LFO, once per block */
        float lfo = 0;
        if (lt != PF_LFO_OFF) {
            s->lfo_ph += in->lfo_rate * len / FS;
            s->lfo_ph -= floorf(s->lfo_ph);
            lfo = sine_tab[(int)(s->lfo_ph * 256)] * in->lfo_depth;
        }
        float pitch_mod = lt == PF_LFO_PITCH ? powf(2.0f, lfo * 0.5f / 12.0f) : 1.0f;   /* up to half a semitone */
        float vol_mod = lt == PF_LFO_VOLUME ? 1.0f - 0.5f * (lfo + in->lfo_depth) : 1.0f;
        float filt_mod = lt == PF_LFO_FILTER ? lfo * 2.0f : 0;                         /* up to 2 octaves */

        float mixbuf[BLOCK] = {0};
        int sounding = 0;
        for (int vi = 0; vi < PF_SYNTH_VOICES; vi++) {
            voice_t *v = &s->v[vi];
            if (v->stage == ENV_OFF) {
                continue;
            }
            sounding++;
            float f = 440.0f * powf(2.0f, (v->note - 69) / 12.0f) * pitch_mod;
            float dt1 = f / FS, dt2 = dt1 * ratio2;
            if (dt2 > 0.49f) {
                dt2 = 0.49f;
            }
            /* filter coefficients for this block, from the envelope's level now */
            float fc = in->cutoff * powf(2.0f, in->env_amt * v->level + filt_mod);
            fc = fc < 20 ? 20 : fc > FS * 0.45f ? FS * 0.45f : fc;
            float g = tanf((float)M_PI * fc / FS);
            float a1 = 1.0f / (1.0f + g * (g + k)), a2 = g * a1, a3 = g * a2;
            for (int i = 0; i < len; i++) {
                switch (v->stage) {
                case ENV_ATTACK:
                    v->level += att;
                    if (v->level >= 1.0f) {
                        v->level = 1.0f;
                        v->stage = ENV_DECAY;
                    }
                    break;
                case ENV_DECAY:
                    v->level += (in->sustain - v->level) * kd;
                    if (in->sustain <= 0.0f && v->level < 0.0005f) {
                        v->stage = ENV_OFF;
                    }
                    break;
                case ENV_RELEASE:
                    v->level -= v->level * kr;
                    if (v->level < 0.0005f) {
                        v->stage = ENV_OFF;
                    }
                    break;
                }
                float x = osc(s, w1, v->ph1, dt1);
                if (in->mix > 0) {
                    x += in->mix * osc(s, w2, v->ph2, dt2);
                }
                x *= mixn;
                v->ph1 += dt1;
                v->ph1 -= v->ph1 >= 1.0f;
                v->ph2 += dt2;
                v->ph2 -= v->ph2 >= 1.0f;
                /* low-pass (state variable, trapezoidal) */
                float v3 = x - v->ic2;
                float v1 = a1 * v->ic1 + a2 * v3;
                float v2 = v->ic2 + a2 * v->ic1 + a3 * v3;
                v->ic1 = 2 * v1 - v->ic1;
                v->ic2 = 2 * v2 - v->ic2;
                mixbuf[i] += v2 * v->level * v->vel;
                if (v->stage == ENV_OFF) {
                    break;
                }
            }
        }
        s->sounding = sounding;
        uint8_t bits[16] = {0};
        for (int vi = 0; vi < PF_SYNTH_VOICES; vi++) {
            if (s->v[vi].stage != ENV_OFF && s->v[vi].stage != ENV_RELEASE) {
                bits[s->v[vi].note / 8] |= 1 << (s->v[vi].note % 8);
            }
        }
        memcpy(s->notes, bits, sizeof(bits));
        float gain = in->gain * vol_mod * 0.55f;
        for (int i = 0; i < len; i++) {
            out[done + i] = (int16_t)(soft_clip(mixbuf[i] * gain) * 30000);
        }
        done += len;
        if (s->seq_on) {
            s->seq_t += len;
        }
    }
}

/* ---------- music text ---------- */

typedef struct {
    ev_t *ev;
    int n, cap;
} evbuf_t;

static bool add_ev(evbuf_t *b, ev_t e)
{
    if (b->n == b->cap) {
        int cap = b->cap ? b->cap * 2 : 64;
        ev_t *p = realloc(b->ev, cap * sizeof(ev_t));
        if (!p) {
            return false;
        }
        b->ev = p;
        b->cap = cap;
    }
    b->ev[b->n++] = e;
    return true;
}

/* in time; at the same moment: offs, then instrument changes, then ons, then the end */
static int ev_cmp(const void *a, const void *b)
{
    static const int RANK[] = {[EV_OFF] = 0, [EV_INSTR] = 1, [EV_ON] = 2, [EV_END] = 3};
    const ev_t *x = a, *y = b;
    if (x->t != y->t) {
        return x->t < y->t ? -1 : 1;
    }
    return RANK[x->type] - RANK[y->type];
}

/* "2", "1/2", ".5", "1.5" -> beats; < 0 if it isn't a length */
static float parse_beats(const char *s)
{
    char *end;
    float a = strtof(s, &end);
    if (end == s) {
        return -1;
    }
    if (*end == '/') {
        float b = strtof(end + 1, &end);
        if (b <= 0) {
            return -1;
        }
        a /= b;
    }
    return *end || a <= 0 || a > 64 ? -1 : a;
}

bool pf_synth_play(pf_synth_t *s, const char *music, char *err, size_t errlen)
{
    evbuf_t b = {0};
    float tempo = 120, beats = 1;
    int vel = 127, oct = 4;
    double t = 0;                           /* seconds */
    const char *p = music;
    char tok[64];
    bool ok = true;
    if (err && errlen) {
        err[0] = 0;
    }
    while (ok) {
        while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n' || *p == '|') {
            p++;
        }
        if (!*p) {
            break;
        }
        if (*p == '#') {
            while (*p && *p != '\n') {
                p++;
            }
            continue;
        }
        int n = 0;
        while (*p && !strchr(" \t\r\n|", *p) && n < (int)sizeof(tok) - 1) {
            tok[n++] = *p++;
        }
        tok[n] = 0;
        uint32_t t0 = (uint32_t)(t * FS);
        if ((tok[0] == 'T' || tok[0] == 't') && isdigit((unsigned char)tok[1])) {
            tempo = strtof(tok + 1, NULL);
            ok = tempo >= 20 && tempo <= 400;
        } else if ((tok[0] == 'V' || tok[0] == 'v') && isdigit((unsigned char)tok[1])) {
            int pct = atoi(tok + 1);
            ok = pct >= 0 && pct <= 100;
            vel = pct * 127 / 100;
        } else if (tok[0] == '@') {
            const pf_instr_t *in = pf_synth_preset(tok + 1);
            ok = in && add_ev(&b, (ev_t){.t = t0, .type = EV_INSTR, .preset = (uint8_t)(in - PF_SYNTH_PRESETS)});
        } else {
            /* notes (or a rest), then ":length" */
            char *colon = strchr(tok, ':');
            if (colon) {
                *colon = 0;
                float bt = parse_beats(colon + 1);
                if (bt < 0) {
                    if (err && errlen) {
                        snprintf(err, errlen, "can't read the length in \"%.20s:%.8s\"", tok, colon + 1);
                    }
                    ok = false;
                    break;
                }
                beats = bt;
            }
            double len = beats * 60.0 / tempo;
            if (!strcmp(tok, "R") || !strcmp(tok, "r") || !strcmp(tok, "-")) {
                t += len;
                continue;
            }
            uint32_t t1 = (uint32_t)((t + len * 0.92) * FS);
            for (char *save = NULL, *nt = strtok_r(tok, "+", &save); ok && nt; nt = strtok_r(NULL, "+", &save)) {
                char name[8];
                size_t nl = strlen(nt);
                /* the octave may be left out: use the last one */
                if (nl && !isdigit((unsigned char)nt[nl - 1]) && nl < 4) {
                    snprintf(name, sizeof(name), "%s%d", nt, oct);
                } else {
                    snprintf(name, sizeof(name), "%.7s", nt);
                }
                int m = pf_synth_note_num(name);
                if (m < 0) {
                    ok = false;
                    break;
                }
                oct = m / 12 - 1;
                ok = add_ev(&b, (ev_t){.t = t0, .type = EV_ON, .note = (uint8_t)m, .vel = (uint8_t)vel}) &&
                     add_ev(&b, (ev_t){.t = t1, .type = EV_OFF, .note = (uint8_t)m});
            }
            if (ok) {
                t += len;
            }
        }
        if (!ok && err && errlen) {
            snprintf(err, errlen, "can't read \"%.20s\"", tok);
        }
        if (t > 3600) {
            ok = false;
            if (err && errlen) {
                snprintf(err, errlen, "longer than an hour");
            }
        }
    }
    if (ok) {
        ok = add_ev(&b, (ev_t){.t = (uint32_t)(t * FS), .type = EV_END});
        if (!ok && err && errlen) {
            snprintf(err, errlen, "not enough memory");
        }
    }
    seq_t *q = ok ? malloc(sizeof(*q)) : NULL;
    if (!q || !ok) {
        free(b.ev);
        free(q);
        return false;
    }
    qsort(b.ev, b.n, sizeof(ev_t), ev_cmp);
    q->ev = b.ev;
    q->n = b.n;
    if (!push(s, (cmd_t){.type = C_SEQ, .ptr = q})) {
        seq_free(q);
        if (err && errlen) {
            snprintf(err, errlen, "busy");
        }
        return false;
    }
    s->seq_on = true;
    return true;
}

void pf_synth_notes(const pf_synth_t *s, uint8_t bits[16])
{
    memcpy(bits, s->notes, 16);
}

/* ---------- recording -> text ---------- */

typedef struct {
    int note, start, end;           /* in 1/16 notes */
} rnote_t;

static int rnote_cmp(const void *a, const void *b)
{
    const rnote_t *x = a, *y = b;
    return x->start != y->start ? x->start - y->start : x->note - y->note;
}

/* steps of a 1/16 note -> beats: 1 -> "1/4", 2 -> "1/2", 4 -> "1", 6 -> "1.5" */
static void beats_text(int steps, char *out, size_t n)
{
    if (steps % 4 == 0) {
        snprintf(out, n, "%d", steps / 4);
    } else if (steps < 4) {
        snprintf(out, n, steps == 2 ? "1/2" : "%d/4", steps);
    } else if (steps % 2 == 0) {
        snprintf(out, n, "%d.5", steps / 4);
    } else {
        snprintf(out, n, "%.2f", steps / 4.0);
    }
}

int pf_synth_notation(const pf_synth_rec_t *ev, int n, int bpm, char *out, size_t outlen)
{
    double step_ms = 60000.0 / bpm / 4;
    rnote_t *nt = malloc(sizeof(rnote_t) * (n ? n : 1));
    if (!nt) {
        return -1;
    }
    int nn = 0;
    uint32_t last = n ? ev[n - 1].ms : 0;
    for (int i = 0; i < n; i++) {
        if (!ev[i].on) {
            continue;
        }
        uint32_t off = last;
        for (int j = i + 1; j < n; j++) {
            if (ev[j].note == ev[i].note) {          /* its off, or the same key again */
                off = ev[j].ms;
                break;
            }
        }
        nt[nn].note = ev[i].note;
        nt[nn].start = (int)(ev[i].ms / step_ms + 0.5);
        nt[nn].end = (int)(off / step_ms + 0.5);
        nn++;
    }
    qsort(nt, nn, sizeof(rnote_t), rnote_cmp);
    size_t o = 0;
    int w = snprintf(out, outlen, "T%d", bpm);
    if (w < 0 || (size_t)w >= outlen) {
        free(nt);
        return -1;
    }
    o = w;
    int base = nn ? nt[0].start : 0, tokens = 0;
    for (int i = 0; i < nn;) {
        int j = i, gmax = 0;
        while (j < nn && nt[j].start == nt[i].start) {
            gmax = nt[j].end > gmax ? nt[j].end : gmax;
            j++;
        }
        int start = nt[i].start - base;
        int next = j < nn ? nt[j].start - base : -1;
        int dur = gmax - base - start;
        if (dur < 1) {
            dur = 1;
        }
        if (next >= 0 && start + dur > next) {
            dur = next - start;                     /* held into the next notes: until they start */
        }
        char tok[64] = "", len[16];
        for (int k = i; k < j; k++) {
            char nm[8];
            pf_synth_note_name(nt[k].note, nm, sizeof(nm));
            size_t tl = strlen(tok);
            snprintf(tok + tl, sizeof(tok) - tl, "%s%s", k > i ? "+" : "", nm);
        }
        beats_text(dur, len, sizeof(len));
        w = snprintf(out + o, outlen - o, "%s%s:%s", tokens % 8 ? " " : "\n", tok, len);
        if (w < 0 || (size_t)w >= outlen - o) {
            free(nt);
            return -1;
        }
        o += w;
        tokens++;
        if (next >= 0 && next > start + dur) {      /* a gap */
            beats_text(next - start - dur, len, sizeof(len));
            w = snprintf(out + o, outlen - o, " R:%s", len);
            if (w < 0 || (size_t)w >= outlen - o) {
                free(nt);
                return -1;
            }
            o += w;
            tokens++;
        }
        i = j;
    }
    free(nt);
    if (o + 2 > outlen) {
        return -1;
    }
    out[o++] = '\n';
    out[o] = 0;
    return (int)o;
}
