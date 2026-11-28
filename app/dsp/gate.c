/* SPDX-License-Identifier: MPL-2.0
 * Copyright (C) 2026 Seth Graves; built on fm1-base by Charles Vestal */
/* The layers, sequencers and voices (gate.h). One compilation unit, -O2.
 *
 * The complex oscillator: two sines, the modulator bending the carrier's phase (phase modulation, which sounds as FM
 * and stays in tune at any depth), as a Buchla 259's modulation oscillator on its principal one.
 * The wavefolder: the 259's five folding cells and direct path as Esqueda, Pontynen, Valimaki and Parker model it
 * (DAFx 2017, eqs 13-18). Their antialiasing (BLAMP) assumes a pure sine in; this one takes an FM pair, so it is
 * antialiased by the first-order antiderivative method instead, each cell's slope taken exactly where both samples
 * sit on one piece (no small differences to lose).
 * The gate: Parker and D'Angelo (DAFx 2013): the audio circuit's state equations (eqs 5-6) with C3's derivative
 * folded in, one 2 x 2 linear system integrated with the trapezoidal rule; the vactrol's current to resistance
 * (eq 39); its sluggishness as a follower that rises in about 12 ms and falls slower, quicker while it is bright.
 *
 * The cost: the gate's coefficients follow the vactrol, which moves over milliseconds, so they are worked out every
 * COEF_N samples (0.18 ms) and held between; the vactrol itself, the FM pair, the folder and the gate's step run
 * every sample. A voice that has gone dark rests until it is struck again, and no more than MAX_BUSY ring at once. */
#include "gate.h"
#include "fastmath.h"

#if defined PLAT_HOST
#define GT_POOL
#else
#define GT_POOL __attribute__((section(".pool")))
#endif
#define BARRIER() __asm__ volatile("" ::: "memory")

/* the sine: 2048 points a turn plus one, linear interpolation */
#define TBITS 11
#define TN (1 << TBITS)
#define FBITS (32 - TBITS)
static float sint[TN + 1] GT_POOL;

/* ---- the 292's parts (Parker and D'Angelo, tables 1 and 2) ---- */
#define C1 1e-9f                       /* farads */
#define C2 2.2e-10f
#define C3 4.7e-9f                     /* in only for the lowpass mode's resonance */
#define R_ALPHA 2e5f                   /* ohms: between the paper's combo (5 M) and VCA (5 k) settings, so a dark
                                        * gate is quiet (about -69 dB at 220 Hz) and a lit one still fully open */
#define VAC_A 3.464f                   /* Rf = A / If^1.4 + B, If in amps (eq 39) */
#define VAC_B 1136.212f
#define LOG2_IF_MIN (-16.6096f)        /* log2(10 uA) */
#define LOG2_IF_SPAN (11.9658f)        /* log2(40 mA / 10 uA) */
#define COEF_N 8u                      /* samples between the gate's coefficients */
#define MOOG_DETUNE 1.0040f            /* the Moog lead's second saw, about 7 cents sharp: the slow beating that
                                        * makes two oscillators sound like one wide one */

/* ---- the 259's folding cells (Esqueda et al. eqs 13-18): above its threshold g a cell gives a x - b sgn(x),
 * else 0; the sum is k1 V1 + .. + k5 V5 + 5 x. Here in the order of their thresholds (the paper's 1, 4, 2, 5, 3),
 * so the cells on at a given level are always the first few ---- */
static const float CA[5] = {0.8333f, 0.5743f, 0.3768f, 0.2673f, 0.2829f};
static const float CB[5] = {0.5000f, 1.0338f, 1.1281f, 1.0907f, 1.5446f};
static const float CG[5] = {0.6000f, 1.8000f, 2.9940f, 4.0800f, 5.4600f};
static const float CK[5] = {-12.000f, 17.647f, -27.777f, 36.363f, -21.428f};
/* between two thresholds the whole folder is a line: with the first n cells on, y = SL[n] x - sgn(x) SB[n] */
static float SL[6], SBN[6];

/* the notes: a pentatonic over two octaves, semitones from the root. No two clash. Minor, or major */
static const float SCALE_MINOR[GT_DEGREES] = {0, 3, 5, 7, 10, 12, 15, 17, 19, 22};
static const float SCALE_MAJOR[GT_DEGREES] = {0, 2, 4, 7, 9, 12, 14, 16, 19, 21};

/* ---- a voice ---- */
#define NV 4                           /* a layer's */
#define MAX_BUSY 9                     /* ringing at once, all layers: past it a layer reuses its own darkest voice.
                                        * Keeps the worst case (every layer fast, long and fully folded) in hand */
#define MAX_BUSY_PAD 7                 /* the same while the pad sounds (its three notes are always on) */
typedef struct {
    uint32_t ph, phm, inc, incm;       /* the carrier's and modulator's phases (2^32 a turn) and steps */
    uint32_t pulse_left;               /* samples left in this strike's pulse */
    float drive_hi;                    /* this strike's LED current */
    float t_down;                      /* this note's vactrol fall, seconds */
    float fold_in;                     /* this note's volts into the folder */
    float vac;                         /* the vactrol, 0 dark .. 1 fully lit */
    float k_up, k_down;                /* its per-sample pull up and down, held between coefficient updates */
    float vx, vo, u1;                  /* the gate's two capacitor voltages and the last input */
    float cp, cq, cr, ca1, ca2;        /* the gate's step, held: x' = (I + hA/2) x + .. solved by */
    float n11, n12, n21, n22;          /* the inverse of (I - hA/2) */
    float fold_x1;                     /* the folder's last input */
    float hz_now, hz_to;               /* its pitch, and where it is sliding (the same unless a lead slides) */
    float glide_k;                     /* how far it slides each COEF_N samples */
    float fold01;                      /* this note's fold, 0..1, before the LFOs */
    float lad[4];                      /* the Moog lead's ladder: four one-poles */
    float lad_a;                       /* its pull, set every COEF_N samples from the light */
    uint32_t vib, age;                 /* its vibrato's phase, and samples since the note was struck */
    uint8_t busy;
} voice_t;

/* ---- a layer ---- */
typedef struct {
    voice_t v[NV];
    uint32_t lfo[3];                   /* the slow LFOs' phases, 2^32 a cycle */
    float lp1, lp2;                    /* its tone: two one-pole lowpasses after its voices */
    float walk_fold, walk_decay;       /* the smooth random walks, -1..1 */
    uint8_t seed_seen;
} layer_t;
static layer_t L[GT_LAYERS];

/* ---- the pad ---- */
static voice_t pv[GT_PAD_VOICES];
static float pad_hz[GT_PAD_VOICES];    /* each note's pitch now (it glides to where the chord says) */
static float pad_drift[GT_PAD_VOICES]; /* each note's slow wander, -1..1 */
static uint32_t pad_breath;            /* the breath's phase, 2^32 a breath */
static float pad_walk_index, pad_walk_fold;   /* the timbre's slow wander, -1..1 */
volatile float gt_pad_light[GT_PAD_VOICES];

/* the chords, semitones from the pad's root: [minor][voicing] */
static const float PAD_CHORD[2][GT_VOICINGS][GT_PAD_VOICES] = {
    {{0, 12, 24}, {0, 7, 12}, {0, 7, 16}, {0, 4, 7}},     /* major: root and octaves, fifth, open, close */
    {{0, 12, 24}, {0, 7, 12}, {0, 7, 15}, {0, 3, 7}},     /* minor */
};

/* the hand-over: main loop -> render */
static gt_state_t cur, pend;
static volatile uint8_t pend_full;

static float clk;                      /* the shared clock, 0..1 a tick */
static uint32_t tick;                  /* ticks since it started */
static uint32_t rng = 0x9E3779B9u;
static void verb_init(void);
static float gain_now;

volatile uint8_t gt_deg[GT_LAYERS][GT_STEPS];
volatile uint8_t gt_on[GT_LAYERS][GT_STEPS];
volatile uint8_t gt_pos[GT_LAYERS];
volatile uint8_t gt_skipped[GT_LAYERS];
volatile float gt_vactrol[GT_LAYERS];
volatile uint32_t gt_strikes;
volatile uint32_t gt_mutations;

static inline uint32_t rnd(void)       /* xorshift32 */
{
    rng ^= rng << 13;
    rng ^= rng >> 17;
    rng ^= rng << 5;
    return rng;
}
static inline float rnd01(void) { return (float)(rnd() >> 8) * (1.0f / 16777216.0f); }
static inline float rnd11(void) { return rnd01() * 2.0f - 1.0f; }

/* a new pattern, by the layer's style. A line is pulled toward the root so the key is heard (A minor's notes are C
 * major's too: without a pull to A, the ear hears C): it starts on the root and comes back to it or its octave often.
 * An arpeggio climbs and falls through the chord (its steps are chord tones, ARP_TONE below). The anchor keeps to the
 * root, fifth and octave. Arpeggios play every step; the others rest here and there */
static void pattern_new(int l)
{
    static const uint8_t ANCHOR[4] = {0, 0, 3, 5};   /* root (twice as likely), fifth, octave */
    static const uint8_t ARP_UPDOWN[10] = {0, 1, 2, 3, 4, 5, 4, 3, 2, 1};
    static const uint8_t ARP_UP[4] = {0, 1, 2, 3};
    static const uint8_t ARP_BROKEN[8] = {0, 2, 1, 3, 2, 4, 3, 5};
    const uint8_t style = cur.layer[l].style;
    const uint32_t shape = rnd() % 3u;
    int i, d = 0;
    for (i = 0; i < GT_STEPS; i++) {
        if (style == GT_STYLE_ARP) {
            gt_deg[l][i] = shape == 0u ? ARP_UPDOWN[i % 10] : shape == 1u ? ARP_UP[i % 4] : ARP_BROKEN[i % 8];
            gt_on[l][i] = 1;
            continue;
        }
        if (style == GT_STYLE_ANCHOR) {
            d = i ? ANCHOR[rnd() & 3u] : 0;
        } else if (i) {
            const uint32_t r = rnd() % 12u;
            if (r < 3u)
                d = (d >= 4 && (rnd() & 1u)) ? 5 : 0;   /* home: the root, or its octave from above */
            else
                d += r < 5u ? 0 : r < 8u ? 1 : r < 11u ? -1 : ((rnd() & 1u) ? 2 : -2);
            if (d < 0)
                d = -d;
            if (d > GT_DEGREES - 1)
                d = 2 * (GT_DEGREES - 1) - d;
        }
        gt_deg[l][i] = (uint8_t)d;
        gt_on[l][i] = (uint8_t)(i == 0 || rnd01() > 0.25f);
    }
}

/* an arpeggio's steps are chord tones, 0..5: root, third, fifth, octave, the third and fifth above it. Where they sit
 * in the pentatonic set: [minor][tone]. So an arpeggio stays on the chord when the keys turn it major or minor */
#define ARP_TONES 6
static const uint8_t ARP_TONE[2][ARP_TONES] = {{0, 2, 3, 5, 7, 8}, {0, 1, 3, 5, 6, 8}};

void gt_pattern_set(int l, const uint8_t *deg, const uint8_t *on)
{
    int i;
    if (l < 0 || l >= GT_LAYERS)
        return;
    for (i = 0; i < GT_STEPS; i++) {
        gt_deg[l][i] = deg[i] < GT_DEGREES ? deg[i] : 0;
        gt_on[l][i] = on[i] ? 1 : 0;
    }
}

void gt_init(void)
{
    int i, l;
    for (i = 0; i <= TN; i++)
        sint[i] = fm_sinf((float)i * (FM_TWO_PI / (float)TN));
    sint[TN] = sint[0];
    verb_init();
    SL[0] = 5.0f;
    SBN[0] = 0.0f;
    for (i = 0; i < 5; i++) {
        SL[i + 1] = SL[i] + CK[i] * CA[i];
        SBN[i + 1] = SBN[i] + CK[i] * CB[i];
    }
    for (l = 0; l < GT_LAYERS; l++) {
        layer_t z = {0};
        gt_layer_t c = {0};
        L[l] = z;
        c.root_hz = 220.0f;
        c.ticks = GT_TICKS;
        c.strike = 0.6f;
        c.decay = 0.5f;
        c.ratio = 1.0f;
        c.length = 8;
        c.level = 1.0f;
        c.tone = 1.0f;
        cur.layer[l] = c;
        gt_pos[l] = GT_STEPS - 1;      /* so the first is step 0 */
        pattern_new(l);
    }
    cur.tempo = 4.0f;
    cur.minor = 1;
    {
        gt_pad_t p = {0};
        p.root_hz = 110.0f;
        p.swell = 12.0f;
        p.bright = 0.5f;
        p.ratio = 1.0f;
        p.voicing = GT_VOICING_OPEN;
        p.tone = 1.0f;
        cur.pad = p;
        for (i = 0; i < GT_PAD_VOICES; i++) {
            voice_t z = {0};
            pv[i] = z;
            pad_hz[i] = 0.0f;
            pad_drift[i] = 0.0f;
        }
        pad_breath = 0;
        pad_walk_index = pad_walk_fold = 0.0f;
    }
    cur.playing = 0;
    clk = 0.999f;                      /* the first tick, and every layer's first step, come at once */
    tick = 0xFFFFFFFFu;
    gain_now = 0.0f;
    pend_full = 0;
}

int gt_commit(const gt_state_t *s)
{
    if (pend_full)
        return 0;
    pend = *s;
    BARRIER();
    pend_full = 1;
    return 1;
}

void gt_panic(void)
{
    int i, l;
    for (l = 0; l < GT_LAYERS; l++)
        for (i = 0; i < NV; i++) {
            voice_t *v = &L[l].v[i];
            v->vac = v->vx = v->vo = v->u1 = v->fold_x1 = 0.0f;
            v->pulse_left = 0;
            v->busy = 0;
        }
    for (i = 0; i < GT_PAD_VOICES; i++) {
        pv[i].vac = pv[i].vx = pv[i].vo = pv[i].u1 = pv[i].fold_x1 = 0.0f;
        pv[i].busy = 0;
    }
    cur.playing = 0;
}

/* ---- the folder ---- */
static inline float cell_F(int c, float x)   /* a cell's antiderivative, 0 below its threshold, continuous at it */
{
    float ax = fm_fabsf(x);
    return ax > CG[c] ? 0.5f * CA[c] * x * x - CB[c] * ax + 0.5f * CB[c] * CG[c] : 0.0f;
}

static inline int fold_piece(float ax)   /* how many cells are on at this level */
{
    return ax <= CG[0] ? 0 : ax <= CG[1] ? 1 : ax <= CG[2] ? 2 : ax <= CG[3] ? 3 : ax <= CG[4] ? 4 : 5;
}

static inline float fold(voice_t *v, float x)   /* antialiased: the curve's mean between the last input and this */
{
    const float x1 = v->fold_x1;
    const int n = fold_piece(fm_fabsf(x));
    float y;
    int c;
    v->fold_x1 = x;
    if (n == fold_piece(fm_fabsf(x1)) && (n == 0 || (x > 0.0f) == (x1 > 0.0f)))   /* one piece: a line's mean */
        return 0.5f * SL[n] * (x + x1) - (n ? (x > 0.0f ? SBN[n] : -SBN[n]) : 0.0f);
    y = 2.5f * (x + x1);               /* across a corner: cell by cell. The direct path, 5 x averaged */
    for (c = 0; c < 5; c++) {
        const float g = CG[c];
        const int on = fm_fabsf(x) > g, on1 = fm_fabsf(x1) > g;
        float s;
        if (!on && !on1)
            break;                     /* nor any cell above it */
        if (on && on1 && (x > 0.0f) == (x1 > 0.0f))
            s = 0.5f * CA[c] * (x + x1) - (x > 0.0f ? CB[c] : -CB[c]);
        else                           /* across this cell's corner: the samples differ by more than a hair here */
            s = (cell_F(c, x) - cell_F(c, x1)) / (x - x1);
        y += CK[c] * s;
    }
    return y;
}

static inline float sine_at(uint32_t p)
{
    uint32_t ix = p >> FBITS;
    float f = (float)(p & ((1u << FBITS) - 1u)) * (1.0f / (float)(1u << FBITS));
    return sint[ix] + (sint[ix + 1] - sint[ix]) * f;
}

/* ---- the timbre's LFOs: three a layer and three on the pad, in Hz. Unrelated speeds (about 6 to 60 s a cycle), so
 * together they never quite repeat, and each layer's apart from the others' so they swell at different times ---- */
static const float LFO_HZ[GT_LAYERS + 1][3] = {
    {0.090f, 0.037f, 0.170f},          /* A */
    {0.050f, 0.023f, 0.080f},          /* B */
    {0.070f, 0.031f, 0.130f},          /* C */
    {0.040f, 0.017f, 0.061f},          /* the pad */
};
static uint32_t pad_lfo[3];

/* the LFOs' blend for the fold (-1..1) and, from the same three in another mix, for the FM depth */
static inline float lfo_fold_mix(const uint32_t *ph)
{
    return (sine_at(ph[0]) + 0.6f * sine_at(ph[1]) + 0.4f * sine_at(ph[2])) * (1.0f / 2.0f);
}
static inline float lfo_index_mix(const uint32_t *ph)
{
    return (0.5f * sine_at(ph[0] + 0x40000000u) + sine_at(ph[1] + 0x80000000u) + 0.5f * sine_at(ph[2])) * (1.0f / 2.0f);
}
static inline void lfo_step(uint32_t *ph, const float *hz, uint32_t k)
{
    int i;
    for (i = 0; i < 3; i++)
        ph[i] += (uint32_t)(hz[i] * (float)k * (4294967296.0f / GT_SR));
}
static inline float fold_volts(float f01)   /* volts into the folder: under its first fold .. 10 V */
{
    f01 = fm_clampf(f01, 0.0f, 1.0f);
    return 0.55f + 9.45f * f01 * f01;
}

/* the gate's coefficients for this vactrol light, and its pulls up and down */
static void coefs(voice_t *v, float res)
{
    const float h = 1.0f / GT_SR, hh = 0.5f / GT_SR;
    const float rf = VAC_A * fm_exp2f(-1.4f * (LOG2_IF_MIN + v->vac * LOG2_IF_SPAN)) + VAC_B, g = 1.0f / rf;
    float a1 = g * (1.0f / C1), a2 = -(g + 1.0f / R_ALPHA) * (1.0f / C1), b1 = g * (1.0f / C2), b2 = -2.0f * b1;
    float p, q, r, m11, m12, m21, m22, idet;
    /* the audio circuit (eqs 5-6), C3's derivative term folded in:
     *   dVx/dt = (b1 Vin + (b2 + b4 a a1) Vx + (b3 + b4 a a2) Vo) / (1 + b4),  b3 = b1
     *   dVo/dt = a1 Vx + a2 Vo */
    if (res > 0.0f) {
        const float b4 = C3 / C2, amax = (2.0f * C1 * R_ALPHA + (C2 + C3) * (R_ALPHA + rf)) / (C3 * R_ALPHA);
        const float a = res * amax, kk = 1.0f / (1.0f + b4);
        p = (b2 + b4 * a * a1) * kk;
        q = (b1 + b4 * a * a2) * kk;
        r = b1 * kk;
    } else {
        p = b2;
        q = b1;
        r = b1;
    }
    m11 = 1.0f - hh * p;
    m12 = -hh * q;
    m21 = -hh * a1;
    m22 = 1.0f - hh * a2;
    idet = 1.0f / (m11 * m22 - m12 * m21);
    v->n11 = m22 * idet;
    v->n12 = -m12 * idet;
    v->n21 = -m21 * idet;
    v->n22 = m11 * idet;
    v->cp = p;
    v->cq = q;
    v->cr = r;
    v->ca1 = a1;
    v->ca2 = a2;
    /* the vactrol: up fast, down slow, both quicker while it is bright (a quick first drop, a long tail) */
    v->k_up = fm_minf(h / (0.012f * (1.0f - 0.9f * v->vac)), 1.0f);
    v->k_down = fm_minf(h / (v->t_down * (0.15f + 0.85f * (1.0f - v->vac))), 1.0f);
}

/* a voice's next sample: the FM pair at this index, the folder, the gate's trapezoidal step:
 * (I - hA/2) x_n = (I + hA/2) x_n-1 + (h/2) B (u_n + u_n-1) */
static inline float voice_out(voice_t *v, float index)
{
    const float hh = 0.5f / GT_SR;
    float m = sine_at(v->phm), turns = index * m * (1.0f / FM_TWO_PI), u, rx, ro;
    turns -= (float)(int32_t)turns;
    if (turns < 0.0f)
        turns += 1.0f;
    u = 0.8f * (1.0f / 3.4f) * fold(v, v->fold_in * sine_at(v->ph + (uint32_t)(turns * 4294967040.0f)));
    v->ph += v->inc;
    v->phm += v->incm;
    rx = v->vx + hh * (v->cp * v->vx + v->cq * v->vo + v->cr * (u + v->u1));
    ro = v->vo + hh * (v->ca1 * v->vx + v->ca2 * v->vo);
    v->vx = fm_flush(v->n11 * rx + v->n12 * ro);
    v->vo = fm_flush(v->n21 * rx + v->n22 * ro);
    v->u1 = u;
    return v->vo;
}

/* the Moog lead's next sample: two saws (polyBLEP, so they don't alias), the second at the ratio and a hair sharp,
 * into a four-pole ladder (Stilson and Smith's, the feedback through tanh so it saturates warmly instead of
 * squealing), then loudness from the vactrol's light, as the Buchla gate would */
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
    return 0.0f;
}
static inline float moog_out(voice_t *v, float drive, float k)
{
    const float s2 = 1.0f / 4294967296.0f;
    const float t1 = (float)v->ph * s2, d1 = (float)v->inc * s2, t2 = (float)v->phm * s2, d2 = (float)v->incm * s2;
    float x = 0.5f * ((2.0f * t1 - 1.0f - blep(t1, d1)) + (2.0f * t2 - 1.0f - blep(t2, d2))), a = v->lad_a;
    v->ph += v->inc;
    v->phm += v->incm;
    x = fm_tanhf(drive * x - k * v->lad[3]);
    v->lad[0] += (x - v->lad[0]) * a;
    v->lad[1] += (v->lad[0] - v->lad[1]) * a;
    v->lad[2] += (v->lad[1] - v->lad[2]) * a;
    v->lad[3] = fm_flush(v->lad[3] + (v->lad[2] - v->lad[3]) * a);
    v->vo = v->lad[3] * (1.5f + 0.75f * k) * v->vac;   /* the resonance's loss made up; the light is the loudness */
    return v->vo;
}

/* ---- the pad: once a block, where each note should be; its gates, every COEF_N samples ---- */
static void pad_block(uint32_t k)
{
    const gt_pad_t *c = &cur.pad;
    const float u = fm_clampf(c->uncert, 0.0f, 1.0f);
    const float *chord = PAD_CHORD[cur.minor ? 1 : 0][c->voicing < GT_VOICINGS ? c->voicing : GT_VOICING_OPEN];
    const float glide = 1.0f - fm_exp2f(-(float)k / (0.35f * GT_SR) * 1.4427f);   /* about 0.35 s to arrive */
    int i;
    pad_breath += (uint32_t)((float)k / (fm_clampf(c->swell, 1.0f, 60.0f) * GT_SR) * 4294967296.0f);
    pad_walk_index = fm_clampf(0.998f * pad_walk_index + 0.02f * rnd11(), -1.0f, 1.0f);
    pad_walk_fold = fm_clampf(0.998f * pad_walk_fold + 0.02f * rnd11(), -1.0f, 1.0f);
    for (i = 0; i < GT_PAD_VOICES; i++) {
        voice_t *v = &pv[i];
        float hz, f;
        pad_drift[i] = fm_clampf(0.999f * pad_drift[i] + 0.01f * rnd11(), -1.0f, 1.0f);
        hz = c->root_hz * fm_exp2f((chord[i] + u * 0.12f * pad_drift[i]) * (1.0f / 12.0f));   /* up to 12 cents */
        if (pad_hz[i] <= 0.0f || !v->busy)
            pad_hz[i] = hz;            /* a note coming in starts where it belongs */
        else
            pad_hz[i] += (hz - pad_hz[i]) * glide;
        v->inc = (uint32_t)(fm_minf(pad_hz[i], 20000.0f) * (4294967296.0f / GT_SR) + 0.5f);
        v->incm = (uint32_t)(fm_minf(pad_hz[i] * c->ratio, 20000.0f) * (4294967296.0f / GT_SR) + 0.5f);
        f = c->fold + u * 0.3f * pad_walk_fold + fm_clampf(c->lfo_fold, 0.0f, 1.0f) * lfo_fold_mix(pad_lfo);
        v->fold_in = fold_volts(f);
        if (c->level > 0.0f && cur.playing && !v->busy) {
            v->vx = v->vo = v->u1 = v->fold_x1 = 0.0f;
            v->vac = 0.0f;
            v->t_down = 0.4f;
            v->busy = 1;
        }
    }
}

/* ---- the sequencer ---- */
static void strike(int l, int degree, float hardness, float fold01, float decay01)
{
    const gt_layer_t *c = &cur.layer[l];
    layer_t *ly = &L[l];
    int i, pick = 0;
    float least = 4.0f;
    voice_t *v;
    const float hz = c->root_hz * fm_exp2f((cur.minor ? SCALE_MINOR : SCALE_MAJOR)[degree] * (1.0f / 12.0f));
    int busy = 0, own = 0, m;
    for (m = 0; m < GT_LAYERS; m++)
        for (i = 0; i < NV; i++)
            busy += L[m].v[i].busy;
    for (i = 0; i < NV; i++)
        own += ly->v[i].busy;
    const int mono = c->glide > 0.01f;   /* a lead: one voice, gliding */
    int was_busy;
    const float step_s = (float)(c->ticks ? c->ticks : GT_TICKS) / ((float)GT_TICKS * fm_clampf(cur.tempo, 0.05f, 20.0f));
    uint32_t pulse;
    for (i = 0; i < NV; i++) {         /* the darkest voice: an idle one, else the one nearest done */
        float d = ly->v[i].busy ? ly->v[i].vac : (busy >= (cur.pad.level > 0.0f ? MAX_BUSY_PAD : MAX_BUSY) && own ? 3.0f : -1.0f);
        if (d < least) {
            least = d;
            pick = i;
        }
    }
    if (mono)
        pick = 0;
    v = &ly->v[pick];
    was_busy = v->busy;
    if (!v->busy) {                    /* a fresh voice starts clean, at its pitch */
        v->vx = v->vo = v->u1 = v->fold_x1 = 0.0f;
        v->vac = 0.0f;
        v->hz_now = hz;
    } else if (!mono) {
        v->hz_now = hz;
    } else {                           /* a lead already sounding slides from where it is: a step quickly, a leap in a
                                        * longer swoop, and now and then (as uncertain as the layer is) a long one */
        const float semis = fm_fabsf(12.0f * fm_log2f(hz / fm_maxf(v->hz_now, 1.0f)));
        float t = fm_clampf(c->glide, 0.0f, 1.0f) * (0.05f + 0.035f * semis);
        if (rnd01() < fm_clampf(c->uncert, 0.0f, 1.0f) * 0.3f)
            t *= 3.0f;
        v->glide_k = 1.0f - fm_exp2f(-(float)COEF_N / (fm_maxf(t, 0.005f) * GT_SR) * 1.4427f);
    }
    v->hz_to = hz;
    v->busy = 1;
    v->age = 0;
    if (!was_busy)
        v->lad[0] = v->lad[1] = v->lad[2] = v->lad[3] = 0.0f;
    v->inc = (uint32_t)(fm_minf(v->hz_now, 20000.0f) * (4294967296.0f / GT_SR) + 0.5f);
    v->incm = (uint32_t)(fm_minf(v->hz_now * c->ratio * (c->moog ? MOOG_DETUNE : 1.0f), 20000.0f) *
                         (4294967296.0f / GT_SR) + 0.5f);
    hardness = fm_clampf(hardness, 0.0f, 1.0f);
    v->drive_hi = 0.5f + 0.5f * hardness;
    pulse = (uint32_t)((0.003f + 0.012f * hardness) * GT_SR);   /* a pluck: 3 .. 15 ms */
    {                                  /* held: that share of the step */
        const uint32_t held = (uint32_t)(fm_clampf(c->hold, 0.0f, 1.0f) * step_s * GT_SR);
        v->pulse_left = held > pulse ? held : pulse;
    }
    v->t_down = 0.06f * fm_exp2f(fm_clampf(decay01, 0.0f, 1.0f) * 5.381f);   /* 60 ms .. 2.5 s */
    v->fold01 = fm_clampf(fold01, 0.0f, 1.0f);
    v->fold_in = fold_volts(v->fold01 + c->lfo_fold * lfo_fold_mix(ly->lfo));
    coefs(v, fm_clampf(c->res, 0.0f, 0.95f));
    gt_strikes++;
}

/* accents: the first of each four steps full, the third medium, the others ghosts. An even tick is a machine; this
 * is a groove */
static const float ACCENT[4] = {1.0f, 0.55f, 0.8f, 0.55f};

static void step(int l)
{
    const gt_layer_t *c = &cur.layer[l];
    layer_t *ly = &L[l];
    const float u = fm_clampf(c->uncert, 0.0f, 1.0f);
    const int len = c->length < 1 ? 1 : c->length > GT_STEPS ? GT_STEPS : c->length;
    int p = gt_pos[l] + 1;
    if (p >= len)
        p = 0;
    gt_pos[l] = (uint8_t)p;

    /* smooth: the two walks wander a little each step */
    ly->walk_fold = fm_clampf(0.85f * ly->walk_fold + 0.3f * rnd11(), -1.0f, 1.0f);
    ly->walk_decay = fm_clampf(0.85f * ly->walk_decay + 0.3f * rnd11(), -1.0f, 1.0f);

    if (!gt_on[l][p]) {
        gt_skipped[l] = 0;
        if (rnd01() < u * 0.03f) {     /* a rest may become a note */
            gt_on[l][p] = 1;
            gt_mutations++;
        }
        return;
    }
    /* probability: this time round it may not play */
    if (rnd01() < u * 0.3f) {
        gt_skipped[l] = 1;
        return;
    }
    gt_skipped[l] = 0;
    /* stepped: the note may move for good, one along the set or the chord (never the first step: it holds the root) */
    if (p && rnd01() < u * 0.08f) {
        const int top = c->style == GT_STYLE_ARP ? ARP_TONES - 1 : GT_DEGREES - 1;
        int d = (int)gt_deg[l][p] + ((rnd() & 1u) ? 1 : -1);
        if (d < 0)
            d = -d;
        if (d > top)
            d = 2 * top - d;
        gt_deg[l][p] = (uint8_t)d;
        gt_mutations++;
    }
    if (p && c->style != GT_STYLE_ARP && rnd01() < u * 0.03f) {   /* or fall silent for good (not the first step,
                                                                     * nor an arpeggio's) */
        gt_on[l][p] = 0;
        gt_mutations++;
    }
    if (c->level > 0.0f)
        strike(l, c->style == GT_STYLE_ARP ? ARP_TONE[cur.minor ? 1 : 0][gt_deg[l][p] % ARP_TONES] : gt_deg[l][p],
               c->strike * ACCENT[p & 3] * (1.0f + u * 0.5f * rnd11()), c->fold + u * 0.35f * ly->walk_fold,
               c->decay + u * 0.4f * ly->walk_decay);
}

/* ---- the render ---- */

/* a tone (0..1) as a one-pole lowpass's pull: cutoff 150 Hz .. 13.5 kHz, exponential. Two in a row make it a
 * gentle 12 dB an octave */
static float tone_coef(float tone)
{
    const float fc = 150.0f * fm_exp2f(fm_clampf(tone, 0.0f, 1.0f) * 6.5f);
    return 1.0f - fm_exp2f(-FM_TWO_PI * fc * (1.0f / GT_SR) * 1.4427f);
}
static float pad_lp1, pad_lp2;

/* ---- the reverb: the lead's space. Two allpasses to diffuse what goes in, then four delay lines fed back through a
 * Householder matrix (each line takes its own echo minus half the sum of all four), each darkened by a one-pole as
 * it goes round, so the tail is warm, not metallic. Left is lines 0 and 2, right 1 and 3: the only stereo in the
 * piece so far. About 3 s to fall 60 dB ---- */
#define VD0 2203
#define VD1 2591
#define VD2 3001
#define VD3 3517
#define VA0 142
#define VA1 379
static float vbuf[VD0 + VD1 + VD2 + VD3 + VA0 + VA1] GT_POOL;
static float *vl[4], *va[2];
static const int VLEN[4] = {VD0, VD1, VD2, VD3}, VALEN[2] = {VA0, VA1};
static int vi[4], vai[2];
static float vg[4], vlp[4];
#define VERB_RT60 3.0f
#define VERB_DAMP 0.38f                /* the one-pole's pull: lower is darker */

static void verb_init(void)
{
    int k, o = 0;
    for (k = 0; k < VD0 + VD1 + VD2 + VD3 + VA0 + VA1; k++)
        vbuf[k] = 0.0f;
    for (k = 0; k < 4; k++) {
        vl[k] = vbuf + o;
        o += VLEN[k];
        vi[k] = 0;
        vlp[k] = 0.0f;
        vg[k] = fm_exp2f(-3.0f * 3.3219f * (float)VLEN[k] / (VERB_RT60 * GT_SR));   /* 10^(-3 len / (rt60 sr)) */
    }
    for (k = 0; k < 2; k++) {
        va[k] = vbuf + o;
        o += VALEN[k];
        vai[k] = 0;
    }
}

static inline void verb(float in, float *l, float *r)
{
    float x = in, d[4], h;
    int k;
    for (k = 0; k < 2; k++) {          /* diffusion: allpass, 0.6 */
        float z = va[k][vai[k]], w = x + 0.6f * z;
        va[k][vai[k]] = fm_flush(w);
        x = z - 0.6f * w;
        if (++vai[k] >= VALEN[k])
            vai[k] = 0;
    }
    for (k = 0; k < 4; k++) {
        vlp[k] = fm_flush(vlp[k] + (vl[k][vi[k]] - vlp[k]) * VERB_DAMP);
        d[k] = vlp[k];
    }
    h = 0.5f * (d[0] + d[1] + d[2] + d[3]);
    for (k = 0; k < 4; k++) {
        vl[k][vi[k]] = fm_flush(x + vg[k] * (d[k] - h));
        if (++vi[k] >= VLEN[k])
            vi[k] = 0;
    }
    *l = 0.5f * (d[0] + d[2]);
    *r = 0.5f * (d[1] + d[3]);
}
#define BLK 64u

static void block(int32_t *out, uint32_t k, float gain)
{
    const float clk_inc = fm_clampf(cur.tempo, 0.05f, 20.0f) * (float)GT_TICKS * (1.0f / GT_SR);
    float moog_open[GT_LAYERS], moog_drive[GT_LAYERS], moog_k[GT_LAYERS];
    float tone_a[GT_LAYERS], send[GT_LAYERS], res[GT_LAYERS], index[GT_LAYERS], bloom[GT_LAYERS], lvl[GT_LAYERS];
    float g0 = gain_now, dg = (gain - gain_now) / (float)k;
    const gt_pad_t *pc = &cur.pad;
    const float pad_lvl = fm_clampf(pc->level, 0.0f, 1.0f) * 0.5f;    /* three held notes: the floor, heard through */
    const float pad_send = fm_clampf(pc->verb, 0.0f, 1.0f) * pad_lvl;
    const float pad_res = fm_clampf(pc->res, 0.0f, 0.95f);
    const float pad_k = (1.0f / GT_SR) / 0.4f;                   /* the gates follow the breath over 0.4 s */
    const float pad_tone = tone_coef(pc->tone);
    float pad_drive[GT_PAD_VOICES], pad_index;
    uint32_t j;
    int i, l;

    pad_block(k);
    pad_index = fm_clampf(pc->index * (1.0f + fm_clampf(pc->uncert, 0.0f, 1.0f) * 0.5f * pad_walk_index +
                                       fm_clampf(pc->lfo_index, 0.0f, 1.0f) * lfo_index_mix(pad_lfo)),
                          0.0f, 10.0f);
    lfo_step(pad_lfo, LFO_HZ[GT_LAYERS], k);
    for (i = 0; i < GT_PAD_VOICES; i++) {   /* the root and fifth hold, a drone; the top note breathes */
        const float br = i == GT_PAD_VOICES - 1 ? fm_clampf(pc->breath, 0.0f, 1.0f) : 0.0f, op = 0.2f + 0.65f * fm_clampf(pc->bright, 0.0f, 1.0f);
        const float s = sine_at(pad_breath + (uint32_t)i * 2147483648u);
        pad_drive[i] = pc->level > 0.0f && cur.playing ? op * (1.0f - br * 0.5f * (1.0f + s)) : 0.0f;
    }

    for (l = 0; l < GT_LAYERS; l++) {
        const gt_layer_t *c = &cur.layer[l];
        res[l] = fm_clampf(c->res, 0.0f, 0.95f);
        index[l] = fm_clampf(c->index, 0.0f, 10.0f);
        bloom[l] = fm_clampf(c->bloom, 0.0f, 1.0f) * 6.0f;   /* radians of index at full light */
        lvl[l] = fm_clampf(c->level, 0.0f, 1.0f);
        tone_a[l] = tone_coef(c->moog ? 0.92f : c->tone);   /* the Moog lead's ladder is its tone */
        {                              /* the timbre's LFOs: the fold of every note sounding, the FM depth */
            layer_t *ly = &L[l];
            const float mf = lfo_fold_mix(ly->lfo) * fm_clampf(c->lfo_fold, 0.0f, 1.0f);
            index[l] = fm_clampf(index[l] * (1.0f + fm_clampf(c->lfo_index, 0.0f, 1.0f) * lfo_index_mix(ly->lfo)),
                                 0.0f, 10.0f);
            for (i = 0; i < NV; i++)
                if (ly->v[i].busy)
                    ly->v[i].fold_in = fold_volts(ly->v[i].fold01 + mf);
            /* the Moog lead: INDEX (0..10) how far the filter opens, the LFOs sweeping it; FOLD the drive, the
             * LFOs sweeping that too; RES the ladder's resonance (4 would ring on its own: kept well under) */
            moog_open[l] = fm_clampf(index[l] * 0.16f, 0.0f, 0.6f);
            moog_drive[l] = 1.0f + 3.0f * fm_clampf(c->fold + mf, 0.0f, 1.0f);
            moog_k[l] = 2.6f * res[l];
            lfo_step(ly->lfo, LFO_HZ[l], k);
        }
        send[l] = fm_clampf(c->verb, 0.0f, 1.0f) * lvl[l];
    }

    for (j = 0; j < k; j++) {
        float mix = 0.0f, wet = 0.0f;
        const int fresh = (j & (COEF_N - 1u)) == 0;
        /* the shared clock: a tick falls on its sample, and each layer steps on the ticks that are its own */
        if (cur.playing) {
            clk += clk_inc;
            if (clk >= 1.0f) {
                clk -= 1.0f;
                tick++;
                for (l = 0; l < GT_LAYERS; l++) {
                    const uint32_t t = cur.layer[l].ticks ? cur.layer[l].ticks : GT_TICKS;
                    if (tick % t == 0u)
                        step(l);
                }
            }
        }
        for (l = 0; l < GT_LAYERS; l++) {
            layer_t *ly = &L[l];
            float sum = 0.0f;
            for (i = 0; i < NV; i++) {
                voice_t *v = &ly->v[i];
                float drive;
                if (!v->busy)
                    continue;
                if (fresh) {
                    const gt_layer_t *c = &cur.layer[l];
                    if (v->hz_now != v->hz_to) {   /* a lead gliding */
                        v->hz_now += (v->hz_to - v->hz_now) * v->glide_k;
                        if (fm_fabsf(v->hz_to - v->hz_now) < 0.01f)
                            v->hz_now = v->hz_to;
                    }
                    if (c->moog || v->hz_now != v->hz_to) {
                        float hz = v->hz_now;
                        if (c->moog) {     /* a vibrato fading in after the first 0.3 s of a note, 5.2 Hz, 10 cents */
                            const float in = fm_clampf(((float)v->age * (1.0f / GT_SR) - 0.3f) * 2.0f, 0.0f, 1.0f);
                            hz *= 1.0f + 0.0058f * in * sine_at(v->vib);
                            v->vib += (uint32_t)(5.2f * (float)COEF_N * (4294967296.0f / GT_SR));
                            v->age += COEF_N;
                            /* the ladder opens with the light: from its tone up as far as INDEX takes it */
                            v->lad_a = tone_coef(fm_clampf(c->tone * 0.55f + moog_open[l] * v->vac, 0.0f, 0.97f));
                        }
                        v->inc = (uint32_t)(fm_minf(hz, 20000.0f) * (4294967296.0f / GT_SR) + 0.5f);
                        v->incm = (uint32_t)(fm_minf(hz * c->ratio * (c->moog ? MOOG_DETUNE : 1.0f), 20000.0f) *
                                             (4294967296.0f / GT_SR) + 0.5f);
                    }
                    coefs(v, res[l]);
                }
                drive = v->pulse_left ? v->drive_hi : 0.0f;
                if (v->pulse_left)
                    v->pulse_left--;
                v->vac += (drive - v->vac) * (drive > v->vac ? v->k_up : v->k_down);

                if (cur.layer[l].moog)
                    moog_out(v, moog_drive[l], moog_k[l]);
                else
                    voice_out(v, index[l] + bloom[l] * v->vac);   /* the strike's light pushes the index (bloom) */
                sum += v->vo;

                /* done: dark, quiet and not being struck. It rests until the next strike */
                if (!v->pulse_left && v->vac < 2e-4f && fm_fabsf(v->vo) < 1e-5f)
                    v->busy = 0;
            }
            ly->lp1 += (sum - ly->lp1) * tone_a[l];   /* its tone */
            ly->lp2 = fm_flush(ly->lp2 + (ly->lp1 - ly->lp2) * tone_a[l]);
            mix += ly->lp2 * lvl[l];
            wet += ly->lp2 * send[l];
        }
        {
            float pad = 0.0f;
            for (i = 0; i < GT_PAD_VOICES; i++) {
                voice_t *v = &pv[i];
                if (!v->busy)
                    continue;
                if (fresh) {
                    coefs(v, pad_res);
                    v->k_up = v->k_down = pad_k;
                }
                v->vac += (pad_drive[i] - v->vac) * v->k_up;
                pad += voice_out(v, pad_index) * (i ? 1.0f : 1.4f);   /* the root a little forward: it is the key */
                if ((pc->level <= 0.0f || !cur.playing) && v->vac < 2e-4f && fm_fabsf(v->vo) < 1e-5f)
                    v->busy = 0;
            }
            pad_lp1 += (pad - pad_lp1) * pad_tone;   /* its tone */
            pad_lp2 = fm_flush(pad_lp2 + (pad_lp1 - pad_lp2) * pad_tone);
            mix += pad_lp2 * pad_lvl;
            wet += pad_lp2 * pad_send;
        }
        {
            float wl, wr, yl, yr;
            verb(wet, &wl, &wr);
            yl = fm_tanhf((mix + wl) * g0 * 0.9f);   /* kept under full scale gently */
            yr = fm_tanhf((mix + wr) * g0 * 0.9f);
            g0 += dg;
            out[2 * j] = (int32_t)(yl * 8388607.0f);
            out[2 * j + 1] = (int32_t)(yr * 8388607.0f);
        }
    }
    for (l = 0; l < GT_LAYERS; l++) {
        float light = 0.0f;
        for (i = 0; i < NV; i++)
            if (L[l].v[i].busy && L[l].v[i].vac > light)
                light = L[l].v[i].vac;
        gt_vactrol[l] = light;
    }
    for (i = 0; i < GT_PAD_VOICES; i++)
        gt_pad_light[i] = pv[i].busy ? pv[i].vac : 0.0f;
    gain_now = gain;
}

void gt_render(int32_t *lr, uint32_t n, float gain)
{
    if (pend_full) {
        int l;
        cur = pend;
        BARRIER();
        pend_full = 0;
        for (l = 0; l < GT_LAYERS; l++)
            if (cur.layer[l].reseed != L[l].seed_seen) {
                L[l].seed_seen = cur.layer[l].reseed;
                rng ^= cur.layer[l].seed | 1u;   /* when it was asked for: a different pattern each time */
                pattern_new(l);
            }
    }
    while (n) {
        uint32_t k = n > BLK ? BLK : n;
        block(lr, k, gain);
        lr += 2 * k;
        n -= k;
    }
}
