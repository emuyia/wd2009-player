// Ported from aram-core by mirusu400 (PolyForm Noncommercial 1.0.0). Contains modified
// parts of Yamaha SMAF Player by Andreas Wendorf (Apache-2.0) and fmFM by but80 (MIT).
// See NOTICE.md.
#include "smaf.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#define PI 3.14159265358979323846
#define CHANNELS 16
#define FM_VOICES 32
#define PCM_VOICES 8
#define MAX_WAVE 63
#define MAX_DEFS 32
#define TAPS 24
#define PHASES 512
#define BLOCK 256
#define VOICE_GAIN 0.32

typedef struct {
    uint8_t multi, tl, ar, dr, sr, rr, sl, ksl, ksr, wave, dt, fb, dvb, dam;
    bool am, vib, sustaining, xof, sus;
} op_patch;

typedef struct {
    int ops, algorithm, note_shift, lfo;
    bool pan_fixed;
    double pan;
    op_patch op[4];
} patch;

typedef struct {
    uint8_t bank_msb, bank_lsb, program, drum_note;
    bool rom_sample;
    patch patch;
} voice_def;

typedef struct { int rate, count; int16_t *pcm; } wave;

typedef enum { EV_NOTE_ON, EV_NOTE_OFF, EV_CONTROL, EV_PROGRAM, EV_BEND, EV_MASTER } event_kind;
typedef struct {
    uint64_t at;
    uint32_t order, id;
    uint8_t kind, channel;
    int16_t a, b;
} event;

typedef enum { ENV_IDLE, ENV_ATTACK, ENV_DECAY, ENV_SUSTAIN, ENV_RELEASE } env_phase;
typedef struct {
    env_phase phase;
    double level, attack, decay, sustain, release, sustain_level;
} envelope;

typedef struct {
    const op_patch *patch;
    envelope env;
    double phase, step, gain, vibrato, tremolo, memory[2];
} operator_;

typedef struct {
    bool active, key_down, held;
    int channel, note;
    uint32_t id;
    double velocity, pan;
    patch patch;
    operator_ op[4];
    double lfo_phase, lfo_step;
} fm_voice;

typedef struct {
    bool active;
    int channel;
    uint32_t id;
    double velocity, pan, position, step;
    const wave *wave;
} pcm_voice;

typedef struct {
    int bank_msb, bank_lsb, program;
    double volume, expression, pan, bend;
    bool hold;
} channel;

struct smaf_player {
    int rate;
    event *events;
    uint32_t event_count, event_capacity, next_event;
    uint64_t cursor, end;
    voice_def defs[MAX_DEFS];
    int def_count;
    wave waves[MAX_WAVE];
    channel channels[CHANNELS];
    fm_voice fm[FM_VOICES];
    pcm_voice pcm[PCM_VOICES];
    int steal_fm, steal_pcm;
    double master;
    double hp, lp, release;
    struct { double in, out, low1, low2; } filter[2];
    double limiter;
};

typedef struct { const uint8_t *p, *end; } bytes;

static uint32_t be32(const uint8_t *p)
{
    return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
}

static bool next_chunk(bytes *in, const uint8_t **id, bytes *body)
{
    if (in->end - in->p < 8) return false;
    uint32_t size = be32(in->p + 4), left = (uint32_t)(in->end - in->p - 8);
    if (size > left) size = left;
    *id = in->p;
    *body = (bytes){in->p + 8, in->p + 8 + size};
    in->p = body->end;
    return true;
}

static uint32_t read_vlq(bytes *in)
{
    uint32_t v = 0;
    while (in->p < in->end) {
        uint8_t b = *in->p++;
        v = v << 7 | (b & 127);
        if (!(b & 128)) break;
    }
    return v;
}

static bool decode_adpcm(wave *w, int rate, const uint8_t *data, uint32_t len)
{
    static const int scale[8] = {230, 230, 230, 230, 307, 409, 512, 614};
    int value = 0, step = 127;
    free(w->pcm);
    *w = (wave){rate, (int)len * 2, malloc((size_t)len * 2 * sizeof(int16_t))};
    if (!w->pcm) return false;
    for (uint32_t i = 0; i < len * 2; i++) {
        int code = data[i / 2] >> (i & 1) * 4 & 15;
        int delta = step >> 3;
        if (code & 1) delta += step >> 2;
        if (code & 2) delta += step >> 1;
        if (code & 4) delta += step;
        value += code & 8 ? -delta : delta;
        value = value > 32767 ? 32767 : value < -32768 ? -32768 : value;
        step = step * scale[code & 7] / 256;
        step = step < 127 ? 127 : step > 24576 ? 24576 : step;
        w->pcm[i] = (int16_t)value;
    }
    return true;
}

// 43 79 06 7f 01, bank, program, drum note, type, packed parameters
static void read_voice(smaf_player *p, const uint8_t *s, uint32_t len)
{
    uint8_t b[40] = {0};
    if (len < 11 || p->def_count == MAX_DEFS) return;
    voice_def *def = &p->defs[p->def_count++];
    *def = (voice_def){.bank_msb = s[5], .bank_lsb = s[6], .program = s[7], .drum_note = s[8],
                       .rom_sample = s[9] != 0};
    int n = 0;
    for (uint32_t i = 10; i < len; i += 8)
        for (uint32_t j = 1; j < 8 && i + j < len && n < 40; j++)
            b[n++] = (uint8_t)(s[i + j] | (s[i] >> (7 - j) & 1) << 7);
    patch *t = &def->patch;
    int pan = b[1] >> 3;
    t->note_shift = 12 * (1 - (b[1] & 3));
    t->pan_fixed = b[2] >> 5 & 1;
    t->pan = pan < 15 ? (pan - 15) / 15.0 : (pan - 15) / 16.0;
    t->algorithm = b[2] & 7;
    t->ops = t->algorithm >= 2 ? 4 : 2;
    t->lfo = b[2] >> 6;
    for (int i = 0; i < t->ops; i++) {
        const uint8_t *o = b + 3 + i * 7;
        t->op[i] = (op_patch){
            .sr = o[0] >> 4, .xof = o[0] >> 3 & 1, .sus = o[0] >> 1 & 1, .ksr = o[0] & 1,
            .rr = o[1] >> 4, .dr = o[1] & 15, .ar = o[2] >> 4, .sl = o[2] & 15,
            .tl = o[3] >> 2, .ksl = o[3] & 3,
            .dam = o[4] >> 5 & 3, .am = o[4] >> 4 & 1, .dvb = o[4] >> 1 & 3, .vib = o[4] & 1,
            .multi = o[5] >> 4, .dt = o[5] & 7, .wave = o[6] >> 3, .fb = o[6] & 7,
            .sustaining = o[0] >> 4 != 0,
        };
    }
}

static event *add_event(smaf_player *p, double ms, event_kind kind, int ch, int a, int b)
{
    if (p->event_count == p->event_capacity) {
        uint32_t n = p->event_capacity ? p->event_capacity * 2 : 256;
        event *more = n > 1u << 20 ? NULL : realloc(p->events, n * sizeof *more);
        if (!more) return NULL;
        p->events = more;
        p->event_capacity = n;
    }
    event *e = &p->events[p->event_count];
    *e = (event){(uint64_t)(ms * p->rate / 1000), p->event_count, 0, (uint8_t)kind, (uint8_t)ch,
                 (int16_t)a, (int16_t)b};
    p->event_count++;
    return e;
}

static void read_exclusive(smaf_player *p, double ms, const uint8_t *s, uint32_t len)
{
    if (len < 6 || memcmp(s, "\x43\x79\x06\x7f", 4)) return;
    if (s[4] == 0) add_event(p, ms, EV_MASTER, 0, s[5], 0);
    else if (s[4] == 1) read_voice(p, s, len - 1);
}

static void read_setup(smaf_player *p, bytes in)
{
    while (in.p < in.end) {
        if (*in.p++ != 0xf0) continue;
        uint32_t len = read_vlq(&in);
        if (len > (uint32_t)(in.end - in.p)) return;
        read_exclusive(p, 0, in.p, len);
        in.p += len;
    }
}

static void read_sequence(smaf_player *p, bytes in, double tick, double gate_tick)
{
    uint8_t velocity[CHANNELS];
    uint32_t notes = 0;
    double ms = 0;
    memset(velocity, 64, sizeof velocity);
    while (in.end - in.p >= 2) {
        ms += read_vlq(&in) * tick;
        if (in.end - in.p < 2 || ms > 3600000) break;
        uint8_t status = *in.p++, ch = status & 15;
        switch (status >> 4) {
        case 8: case 9: {
            int note = *in.p++ & 127;
            if (status >> 4 == 9 && in.p < in.end) velocity[ch] = *in.p++ & 127;
            uint32_t gate = read_vlq(&in);
            if (!gate) break;
            event *on = add_event(p, ms, EV_NOTE_ON, ch, note, velocity[ch]);
            if (on) on->id = ++notes;
            event *off = add_event(p, ms + gate * gate_tick, EV_NOTE_OFF, ch, note, 0);
            if (off) off->id = notes;
            break;
        }
        case 11: add_event(p, ms, EV_CONTROL, ch, in.p[0] & 127, in.p[1] & 127); in.p += 2; break;
        case 12: add_event(p, ms, EV_PROGRAM, ch, *in.p++ & 127, 0); break;
        case 14: add_event(p, ms, EV_BEND, ch, (in.p[0] & 127) + (in.p[1] & 127) * 128 - 8192, 0); in.p += 2; break;
        case 10: in.p += 2; break;
        case 13: in.p += 1; break;
        case 15:
            if (status == 0xf0) {
                uint32_t len = read_vlq(&in);
                if (len > (uint32_t)(in.end - in.p)) return;
                read_exclusive(p, ms, in.p, len);
                in.p += len;
            } else if (status == 0xff) {
                uint8_t meta = *in.p++;
                p->end = (uint64_t)(ms * p->rate / 1000);
                if (meta == 0x2f) return;
                if (meta && in.p < in.end) in.p += 1 + *in.p;
                if (in.p > in.end) return;
            }
            break;
        default: break;
        }
    }
    p->end = (uint64_t)(ms * p->rate / 1000);
}

static double time_base(uint8_t v)
{
    static const double ms[2][4] = {{1, 2, 4, 5}, {10, 20, 40, 50}};
    return ms[v >> 4 & 1][v & 3];
}

static void read_waves(smaf_player *p, bytes in)
{
    const uint8_t *id;
    bytes b;
    while (next_chunk(&in, &id, &b)) {
        if (memcmp(id, "Mwa", 3) || id[3] < 1 || id[3] > MAX_WAVE || b.end - b.p <= 3 || b.p[0] != 0x20) continue;
        int rate = b.p[1] << 8 | b.p[2];
        if (rate) decode_adpcm(&p->waves[id[3] - 1], rate, b.p + 3, (uint32_t)(b.end - b.p - 3));
    }
}

static void read_track(smaf_player *p, bytes in)
{
    if (in.end - in.p < 20 || in.p[0] != 2) return; // mobile standard, uncompressed
    double tick = time_base(in.p[2]), gate = time_base(in.p[3]);
    const uint8_t *id;
    bytes b;
    in.p += 20;
    while (next_chunk(&in, &id, &b)) {
        if (!memcmp(id, "Mtsu", 4)) read_setup(p, b);
        else if (!memcmp(id, "Mtsq", 4)) read_sequence(p, b, tick, gate);
        else if (!memcmp(id, "Mtsp", 4)) read_waves(p, b);
    }
}

static int by_time(const void *x, const void *y)
{
    const event *a = x, *b = y;
    if (a->at != b->at) return a->at < b->at ? -1 : 1;
    return a->order < b->order ? -1 : a->order > b->order;
}

static double attack_step(int rate, int ksr, int key_scale, double hz)
{
    static const double seconds[2][9] = {
        {3.07068, 3.07068, 3.07068, 2.45670, 2.45670, 2.04699, 2.04699, 1.75471, 1.75471},
        {3.07082, 2.45660, 1.75489, 1.22816, 0.87737, 0.61414, 0.43876, 0.30714, 0.21935},
    };
    if (!rate) return 0;
    double samples = seconds[ksr][(key_scale + 1) / 2] / (1 << (rate - 1)) * hz;
    return samples > 1 ? 1 / samples : 1;
}

static double decay_factor(int rate, int ksr, int key_scale, double hz)
{
    static const double db[2][16] = {
        {17.9342, 17.9342, 17.9342, 17.9342, 17.9342, 22.4116, 22.4116, 22.4116, 22.4116, 26.9076,
         26.9076, 26.9076, 26.9076, 31.3661, 31.3661, 31.3661},
        {17.9465, 22.4376, 22.4376, 31.4026, 31.4026, 44.8696, 44.8696, 62.7959, 62.7959, 89.6707,
         89.6707, 125.5546, 125.5546, 179.2684, 179.2684, 250.9128},
    };
    return rate ? pow(10, -db[ksr][key_scale] / 2 * (1 << rate) / 16 / hz / 10) : 1;
}

static double env_next(envelope *e, bool sustaining)
{
    const double floor_ = 1.0 / 32768;
    switch (e->phase) {
    case ENV_IDLE: return 0;
    case ENV_ATTACK:
        e->level += e->attack;
        if (e->level >= 1) { e->level = 1; e->phase = ENV_DECAY; }
        break;
    case ENV_DECAY:
        e->level *= e->decay;
        if (e->level <= e->sustain_level || e->level <= floor_) {
            e->level = e->sustain_level;
            e->phase = e->level == 0 ? ENV_IDLE : sustaining ? ENV_SUSTAIN : ENV_RELEASE;
        }
        break;
    case ENV_SUSTAIN: case ENV_RELEASE:
        e->level *= e->phase == ENV_SUSTAIN ? e->sustain : e->release;
        if (e->level <= floor_) { e->level = 0; e->phase = ENV_IDLE; }
        break;
    }
    return e->level;
}

#define SINE_SIZE 4096
static float sine[SINE_SIZE + 1];
static float kernel[PHASES][TAPS];

static void build_tables(void)
{
    if (sine[SINE_SIZE / 4] != 0) return;
    for (int p = 0; p < PHASES; p++) {
        double total = 0, row[TAPS];
        for (int t = 0; t < TAPS; t++) {
            double x = t - (TAPS / 2 - 1) - (double)p / PHASES, w = (x / (TAPS / 2) + 1) / 2, s = 0.95 * PI * x;
            double window = w <= 0 || w >= 1 ? 0 : 0.42 - 0.5 * cos(2 * PI * w) + 0.08 * cos(4 * PI * w);
            row[t] = (x == 0 ? 1 : sin(s) / s) * window;
            total += row[t];
        }
        for (int t = 0; t < TAPS; t++) kernel[p][t] = (float)(row[t] / total);
    }
    for (int i = 0; i <= SINE_SIZE; i++) sine[i] = (float)sin(2 * PI * i / SINE_SIZE);
}

static double base_wave(int shape, double x) // sine, clipped sine, triangle, saw
{
    if (shape == 2) return x < 0.25 ? x * 4 : x < 0.75 ? 2 - x * 4 : x * 4 - 4;
    if (shape == 3) return x < 0.5 ? x * 2 : x * 2 - 2;
    double pos = x * SINE_SIZE;
    int i = (int)pos & (SINE_SIZE - 1);
    double v = sine[i] + (sine[i + 1] - sine[i]) * (pos - floor(pos));
    if (shape == 1) { v *= 1.41421356; v = v > 1 ? 1 : v < -1 ? -1 : v; }
    return v;
}

static double waveform(int w, double x)
{
    x -= floor(x);
    int shape = w >> 3;
    double half = x < 0.5 ? x : x - 0.5;
    switch (w & 7) {
    case 0: return base_wave(shape, x);
    case 1: return x < 0.5 ? base_wave(shape, x) : 0;
    case 2: return base_wave(shape, half);
    case 3: return half < 0.25 ? base_wave(shape, half) : 0;
    case 4: return x < 0.5 ? base_wave(shape, x * 2) : 0;
    case 5: return x < 0.5 ? base_wave(shape, (x < 0.25 ? x : x - 0.25) * 2) : 0;
    case 6:
        if (shape == 0) return x < 0.5 ? 1 : -1;
        if (shape == 1) return x < 0.5 ? 1 : 0;
        if (shape == 2) return half < 0.25 ? 1 : 0;
        return x < 0.25 ? 1 : x < 0.5 ? -1 : 0;
    default:
        if (shape) return 0;
        int i = (int)(x * 1024);
        return i < 512 ? pow(2, -i / 16.0) : -pow(2, -(1024 - i) / 16.0);
    }
}

static double note_hz(double note) { return 440 * pow(2, (note - 69) / 12); }

static int key_scale(double hz, int *block, int *fnum)
{
    int b = (int)floor((69 + 12 * log2(hz > 1 ? hz / 440 : 1.0 / 440) - 9) / 12);
    b = b < 0 ? 0 : b > 7 ? 7 : b;
    int f = (int)(hz * (524288.0 / 48000 * 0.5) / pow(2, b - 2) + 0.5);
    while (f > 1024 && b < 7) { b++; f = (f + 1) >> 1; }
    if (f > 1024) f = 1024;
    *block = b;
    *fnum = f;
    int k = b * 2 + (f >> 9);
    return k > 15 ? 15 : k;
}

static void set_pitch(operator_ *o, double hz, int rate)
{
    static const double multiple[16] = {0.5, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 10, 12, 12, 15, 15};
    static const double detune[4][16] = {
        {0},
        {0, 0, .05, .05, .05, .05, .09, .09, .14, .14, .18, .23, .27, .32, .37, .37},
        {.05, .05, .09, .09, .14, .14, .18, .23, .27, .32, .41, .46, .59, .64, .73, .73},
        {.09, .09, .14, .14, .18, .23, .28, .32, .41, .46, .59, .64, .87, .91, 1, 1},
    };
    static const double base[4] = {0, .08, 1.0 / 15, 1.0 / 15};
    static const double per_block[4] = {0, 3, 1.5, 6.01}, per_fnum[4] = {0, .38, .185, .75};
    const op_patch *t = o->patch;
    int block, fnum, k = key_scale(hz, &block, &fnum), high = fnum >> 5 > 15 ? 15 : fnum >> 5;
    double d = detune[t->dt & 3][k];
    o->step = (hz + (t->dt & 4 ? -d : d)) * multiple[t->multi] / rate;
    double db = base[t->ksl] - per_block[t->ksl] * (block - 2) - per_fnum[t->ksl] * (high - 7);
    o->gain = t->tl >= 63 ? 0 : pow(10, -0.75 * t->tl / 20);
    if (t->ksl && block >= 2 && db < 0) o->gain *= pow(10, db / 20);
}

static void start_fm(smaf_player *p, const event *e, const patch *t)
{
    static const double lfo_hz[4] = {1.8, 4, 6, 9.7};
    static const double vibrato[4] = {.00196, .00387, .00774, .01548}, tremolo[4] = {.129, .242, .424, .669};
    channel *c = &p->channels[e->channel];
    fm_voice *v = NULL;
    for (int i = 0; !v && i < FM_VOICES; i++)
        if (!p->fm[i].active) v = &p->fm[i];
    if (!v) v = &p->fm[p->steal_fm++ % FM_VOICES];
    *v = (fm_voice){.active = true, .key_down = true, .channel = e->channel, .note = e->a + t->note_shift,
                    .id = e->id, .velocity = e->b * e->b / 16129.0, .pan = t->pan_fixed ? t->pan : c->pan,
                    .patch = *t, .lfo_step = lfo_hz[t->lfo] / p->rate};
    double hz = note_hz(v->note + c->bend);
    int block, fnum, k = key_scale(hz, &block, &fnum);
    for (int i = 0; i < t->ops; i++) {
        operator_ *o = &v->op[i];
        const op_patch *s = o->patch = &v->patch.op[i];
        o->vibrato = s->vib ? vibrato[s->dvb] : 0;
        o->tremolo = s->am ? tremolo[s->dam] : 0;
        set_pitch(o, hz, p->rate);
        o->env = (envelope){
            .phase = s->ar ? ENV_ATTACK : ENV_IDLE,
            .attack = attack_step(s->ar, s->ksr, k, p->rate),
            .decay = decay_factor(s->dr, s->ksr, k, p->rate),
            .sustain = decay_factor(s->sr, s->ksr, k, p->rate),
            .release = decay_factor(s->rr, s->ksr, k, p->rate),
            .sustain_level = s->sl >= 15 ? 0 : pow(10, -3.0 * s->sl / 20),
        };
    }
}

static void release_fm(fm_voice *v, bool pedal)
{
    v->key_down = false;
    v->held = false;
    for (int i = 0; i < v->patch.ops; i++) {
        operator_ *o = &v->op[i];
        if (pedal && o->patch->sus) v->held = true;
        else if (!o->patch->xof && o->env.phase != ENV_IDLE) o->env.phase = ENV_RELEASE;
    }
}

static double run_op(fm_voice *v, int i, double modulation, double lfo)
{
    static const double depth[8] = {0, 1 / 32.0, 1 / 16.0, 1 / 8.0, 1 / 4.0, 1 / 2.0, 1, 2};
    operator_ *o = &v->op[i];
    double level = env_next(&o->env, o->patch->sustaining), out = 0;
    if (o->step < 0.5) {
        o->phase += o->step * (1 + o->vibrato * lfo);
        o->phase -= floor(o->phase);
        double feedback = (o->memory[0] + o->memory[1]) * 0.5 * depth[o->patch->fb];
        out = waveform(o->patch->wave, o->phase + modulation + feedback) * o->gain * level *
              (1 - o->tremolo * (0.5 + 0.5 * lfo));
    }
    o->memory[1] = o->memory[0];
    o->memory[0] = out;
    return out;
}

static double run_fm(fm_voice *v)
{
    const double k = 4;
    double a, b, c, d, out, lfo;
    v->lfo_phase += v->lfo_step;
    if (v->lfo_phase >= 1) v->lfo_phase -= 1;
    lfo = base_wave(0, v->lfo_phase);
    a = run_op(v, 0, 0, lfo);
    switch (v->patch.algorithm) {
    case 0: out = run_op(v, 1, a * k, lfo); break;
    case 1: out = a + run_op(v, 1, 0, lfo); break;
    case 2: b = run_op(v, 1, 0, lfo); c = run_op(v, 2, 0, lfo); out = a + b + c + run_op(v, 3, 0, lfo); break;
    case 3: b = run_op(v, 1, 0, lfo); c = run_op(v, 2, b * k, lfo); out = run_op(v, 3, (a + c) * k, lfo); break;
    case 4: b = run_op(v, 1, a * k, lfo); c = run_op(v, 2, b * k, lfo); out = run_op(v, 3, c * k, lfo); break;
    case 5: b = run_op(v, 1, a * k, lfo); c = run_op(v, 2, 0, lfo); out = b + run_op(v, 3, c * k, lfo); break;
    case 6: b = run_op(v, 1, 0, lfo); c = run_op(v, 2, b * k, lfo); out = a + run_op(v, 3, c * k, lfo); break;
    default: b = run_op(v, 1, 0, lfo); c = run_op(v, 2, b * k, lfo); d = run_op(v, 3, 0, lfo); out = a + c + d; break;
    }
    bool live = false;
    for (int i = 0; i < v->patch.ops; i++) live |= v->op[i].env.phase != ENV_IDLE;
    v->active = live;
    return out * 0.7;
}

// stand-ins for the voices in the chip's ROM
static patch preset(int program)
{
    // multiple, level, decay, waveform, sustained
    static const uint8_t family[16][5] = {
        {1, 20, 7, 0, 0}, {2, 14, 6, 0, 0}, {1, 20, 2, 0, 1}, {1, 20, 5, 0, 0},
        {2, 20, 4, 0, 0}, {1, 20, 1, 0, 1}, {1, 20, 6, 0, 1}, {3, 20, 6, 0, 1},
        {1, 26, 6, 0, 1}, {1, 28, 6, 0, 1}, {4, 20, 6, 1, 0}, {1, 20, 6, 2, 1},
        {6, 20, 6, 3, 0}, {2, 20, 6, 0, 0}, {8, 20, 10, 1, 0}, {12, 20, 12, 4, 0},
    };
    const uint8_t *f = family[program >> 3 & 15];
    return (patch){.ops = 2, .op = {
        {.multi = f[0], .tl = f[1], .ar = 15, .dr = f[2], .sr = 2, .rr = 7, .sl = 4, .wave = f[3],
         .sustaining = true, .sus = true},
        {.multi = 1, .ar = 15, .dr = 4, .sr = f[4] ? 0 : 1, .rr = 7, .sl = 2, .sustaining = true, .sus = true},
    }};
}

static void start_pcm(smaf_player *p, const event *e, const wave *w)
{
    pcm_voice *v = NULL;
    for (int i = 0; !v && i < PCM_VOICES; i++)
        if (!p->pcm[i].active) v = &p->pcm[i];
    if (!v) v = &p->pcm[p->steal_pcm++ % PCM_VOICES];
    // linear, as squaring makes the music too quiet
    *v = (pcm_voice){.active = true, .channel = e->channel, .id = e->id, .velocity = e->b / 127.0,
                     .pan = p->channels[e->channel].pan, .step = (double)w->rate / p->rate, .wave = w};
}

static double run_pcm(pcm_voice *v)
{
    const int16_t *pcm = v->wave->pcm;
    int at = (int)v->position, last = v->wave->count - 1;
    if (at > last) { v->active = false; return 0; }
    const float *row = kernel[(int)((v->position - at) * PHASES)];
    float sum = 0;
    v->position += v->step;
    at -= TAPS / 2 - 1;
    if (at >= 0 && at + TAPS <= last) {
        for (int t = 0; t < TAPS; t++) sum += pcm[at + t] * row[t];
    } else {
        for (int t = 0; t < TAPS; t++) {
            int i = at + t < 0 ? 0 : at + t > last ? last : at + t;
            sum += pcm[i] * row[t];
        }
    }
    return sum / 32768;
}

// notes of bank 125 that play recordings
static int wave_number(int note)
{
    return note <= 12 ? note + 1 : note >= 92 && note <= 110 ? note - 78 : 0;
}

static void reset_channels(smaf_player *p)
{
    for (int i = 0; i < CHANNELS; i++) p->channels[i] = (channel){.volume = 100 / 127.0, .expression = 1};
}

static void note_on(smaf_player *p, const event *e)
{
    const channel *c = &p->channels[e->channel];
    if (c->bank_msb == 125 && c->bank_lsb == 0) {
        int n = wave_number(e->a);
        if (n) {
            if (p->waves[n - 1].pcm) start_pcm(p, e, &p->waves[n - 1]);
            return;
        }
    }
    const voice_def *found = NULL;
    for (int i = 0; i < p->def_count; i++) {
        const voice_def *d = &p->defs[i];
        if (d->bank_msb != c->bank_msb || d->bank_lsb != c->bank_lsb || d->program != c->program) continue;
        if (d->drum_note == e->a) { found = d; break; }
        if (!d->drum_note && !found) found = d;
    }
    if (found && found->rom_sample) return;
    if (found) {
        start_fm(p, e, &found->patch);
    } else {
        patch t = preset(c->program);
        start_fm(p, e, &t);
    }
}

static void note_off(smaf_player *p, const event *e)
{
    for (int i = 0; i < FM_VOICES; i++)
        if (p->fm[i].active && p->fm[i].key_down && p->fm[i].id == e->id)
            release_fm(&p->fm[i], p->channels[e->channel].hold);
    for (int i = 0; i < PCM_VOICES; i++)
        if (p->pcm[i].id == e->id) p->pcm[i].active = false;
}

static void set_pedal(smaf_player *p, int ch, bool hold)
{
    p->channels[ch].hold = hold;
    for (int i = 0; !hold && i < FM_VOICES; i++)
        if (p->fm[i].active && p->fm[i].channel == ch && p->fm[i].held && !p->fm[i].key_down)
            release_fm(&p->fm[i], false);
}

static void play_event(smaf_player *p, const event *e)
{
    channel *c = &p->channels[e->channel];
    switch (e->kind) {
    case EV_NOTE_ON: note_on(p, e); break;
    case EV_NOTE_OFF: note_off(p, e); break;
    case EV_PROGRAM: c->program = e->a; break;
    case EV_MASTER: p->master = e->a / 127.0; break;
    case EV_BEND:
        c->bend = e->a / 8192.0 * 2;
        for (int i = 0; i < FM_VOICES; i++) {
            fm_voice *v = &p->fm[i];
            for (int o = 0; v->active && v->channel == e->channel && o < v->patch.ops; o++)
                set_pitch(&v->op[o], note_hz(v->note + c->bend), p->rate);
        }
        break;
    case EV_CONTROL:
        switch (e->a) {
        case 0: c->bank_msb = e->b; break;
        case 32: c->bank_lsb = e->b; break;
        case 7: c->volume = e->b / 127.0; break;
        case 11: c->expression = e->b / 127.0; break;
        case 64: set_pedal(p, e->channel, e->b >= 64); break;
        case 10:
            c->pan = (e->b - 64) / 64.0;
            for (int i = 0; i < FM_VOICES; i++)
                if (p->fm[i].channel == e->channel && !p->fm[i].patch.pan_fixed) p->fm[i].pan = c->pan;
            for (int i = 0; i < PCM_VOICES; i++)
                if (p->pcm[i].channel == e->channel) p->pcm[i].pan = c->pan;
            break;
        default: break;
        }
        break;
    }
}

static void finish_score(smaf_player *p)
{
    for (int i = 0; i < FM_VOICES; i++)
        if (p->fm[i].active && (p->fm[i].key_down || p->fm[i].held)) release_fm(&p->fm[i], false);
    for (int i = 0; i < CHANNELS; i++) p->channels[i].hold = false;
}

smaf_player *smaf_open(const uint8_t *data, size_t len, int sample_rate)
{
    if (len < 16 || memcmp(data, "MMMD", 4)) return NULL;
    smaf_player *p = calloc(1, sizeof *p);
    if (!p) return NULL;
    p->rate = sample_rate;
    p->master = 1;
    p->hp = exp(-2 * PI * 20 / sample_rate);
    p->lp = 1 - exp(-2 * PI * 10000 / sample_rate);
    p->release = exp(-1 / (0.15 * sample_rate));
    build_tables();
    reset_channels(p);
    bytes in = {data + 8, data + len}, b;
    const uint8_t *id;
    while (next_chunk(&in, &id, &b))
        if (!memcmp(id, "MTR", 3)) read_track(p, b);
    if (!p->event_count) { smaf_close(p); return NULL; }
    qsort(p->events, p->event_count, sizeof *p->events, by_time);
    if (p->events[p->event_count - 1].at > p->end) p->end = p->events[p->event_count - 1].at;
    return p;
}

void smaf_close(smaf_player *p)
{
    if (!p) return;
    for (int i = 0; i < MAX_WAVE; i++) free(p->waves[i].pcm);
    free(p->events);
    free(p);
}

static void voice_gains(const smaf_player *p, int ch, double velocity, double pan, double *left, double *right)
{
    const channel *c = &p->channels[ch];
    double gain = velocity * c->volume * c->expression * p->master * VOICE_GAIN, angle = (pan + 1) * PI / 4;
    *left = gain * cos(angle);
    *right = gain * sin(angle);
}

static bool render_block(smaf_player *p, float *out, int n, float gain)
{
    double mix[2][BLOCK] = {{0}}, left, right;
    bool sounding = false;
    for (int i = 0; i < FM_VOICES; i++) {
        fm_voice *v = &p->fm[i];
        if (!v->active) continue;
        sounding = true;
        voice_gains(p, v->channel, v->velocity, v->pan, &left, &right);
        for (int s = 0; s < n && v->active; s++) {
            double x = run_fm(v);
            mix[0][s] += x * left;
            mix[1][s] += x * right;
        }
    }
    for (int i = 0; i < PCM_VOICES; i++) {
        pcm_voice *v = &p->pcm[i];
        if (!v->active) continue;
        sounding = true;
        voice_gains(p, v->channel, v->velocity, v->pan, &left, &right);
        for (int s = 0; s < n && v->active; s++) {
            double x = run_pcm(v);
            mix[0][s] += x * left;
            mix[1][s] += x * right;
        }
    }
    // DC block, 10 kHz low-pass, limiter
    for (int s = 0; s < n; s++) {
        double x[2], peak = 0;
        for (int c = 0; c < 2; c++) {
            double in = mix[c][s];
            p->filter[c].out = p->hp * (p->filter[c].out + in - p->filter[c].in);
            p->filter[c].in = in;
            p->filter[c].low1 += p->lp * (p->filter[c].out - p->filter[c].low1);
            p->filter[c].low2 += p->lp * (p->filter[c].low1 - p->filter[c].low2);
            x[c] = p->filter[c].low2;
            if (fabs(x[c]) > peak) peak = fabs(x[c]);
        }
        p->limiter = peak > p->limiter * p->release ? peak : p->limiter * p->release;
        double g = p->limiter > 0.92 ? gain * 0.92 / p->limiter : gain;
        out[s * 2] += (float)(x[0] * g);
        out[s * 2 + 1] += (float)(x[1] * g);
    }
    return sounding;
}

bool smaf_render(smaf_player *p, float *out, int frames, float gain, bool repeat)
{
    while (frames > 0) {
        while (p->next_event < p->event_count && p->events[p->next_event].at <= p->cursor)
            play_event(p, &p->events[p->next_event++]);
        bool over = p->next_event == p->event_count && p->cursor >= p->end;
        if (over && p->cursor == p->end) finish_score(p);
        if (over && repeat) {
            p->cursor = 0;
            p->next_event = 0;
            reset_channels(p);
            if (p->end == 0) return false;
            continue;
        }
        uint64_t until = p->next_event < p->event_count ? p->events[p->next_event].at
                       : p->cursor < p->end ? p->end : p->cursor + BLOCK;
        int n = frames < BLOCK ? frames : BLOCK;
        if (until - p->cursor < (uint64_t)n) n = (int)(until - p->cursor);
        bool sounding = render_block(p, out, n, gain);
        if (over && (!sounding || p->cursor > p->end + (uint64_t)p->rate * 2)) return false;
        p->cursor += (uint64_t)n;
        out += n * 2;
        frames -= n;
    }
    return true;
}

uint64_t smaf_position(const smaf_player *p) { return p ? p->cursor : 0; }

static void skip(smaf_player *p, uint64_t samples)
{
    for (int i = 0; i < FM_VOICES; i++) {
        fm_voice *v = &p->fm[i];
        bool live = false;
        for (int k = 0; v->active && k < v->patch.ops; k++) {
            operator_ *o = &v->op[k];
            for (uint64_t s = 0; s < samples && o->env.phase != ENV_IDLE; s++) env_next(&o->env, o->patch->sustaining);
            o->phase += o->step * (double)samples;
            o->phase -= floor(o->phase);
            live |= o->env.phase != ENV_IDLE;
        }
        v->active = live;
        v->lfo_phase += v->lfo_step * (double)samples;
        v->lfo_phase -= floor(v->lfo_phase);
    }
    for (int i = 0; i < PCM_VOICES; i++) {
        pcm_voice *v = &p->pcm[i];
        if (!v->active) continue;
        v->position += v->step * (double)samples;
        v->active = v->position < v->wave->count;
    }
}

void smaf_seek(smaf_player *p, uint64_t position)
{
    if (position > (uint64_t)p->rate * 600) return;
    // the filters need the last 0.1 s
    uint64_t left = (uint64_t)p->rate / 10, from = position > left ? position - left : 0;
    if (from > p->end) from = p->end;
    while (p->cursor < from) {
        while (p->next_event < p->event_count && p->events[p->next_event].at <= p->cursor)
            play_event(p, &p->events[p->next_event++]);
        uint64_t until = p->next_event < p->event_count ? p->events[p->next_event].at : from;
        if (until > from) until = from;
        skip(p, until - p->cursor);
        p->cursor = until;
    }
    while (p->cursor < position) {
        float quiet[BLOCK * 2] = {0};
        left = position - p->cursor;
        if (!smaf_render(p, quiet, left < BLOCK ? (int)left : BLOCK, 0, false)) break;
    }
}
