/* SPDX-License-Identifier: MPL-2.0
 * Copyright (C) 2026 Seth Graves; built on fm1-base by Charles Vestal */
/* The voices and the sequencer (gate.h). One compilation unit, -O2.
 *
 * The complex oscillator: two sines, the modulator bending the carrier's phase (phase modulation, which sounds as FM
 * and stays in tune at any depth), as a Buchla 259's modulation oscillator on its principal one.
 * The wavefolder: the 259's five folding cells and direct path as Esqueda, Pontynen, Valimaki and Parker model it
 * (DAFx 2017, eqs 13-18). Their antialiasing (BLAMP) assumes a pure sine in; this one takes an FM pair, so it is
 * antialiased by the first-order antiderivative method instead, each cell's slope taken exactly where both samples
 * sit on one piece (no small differences to lose).
 * The gate: Parker and D'Angelo (DAFx 2013): the audio circuit's state equations (eqs 5-6) with C3's derivative
 * folded in, one 2 x 2 linear system integrated with the trapezoidal rule; the vactrol's current to resistance
 * (eq 39); its sluggishness as a follower that rises in about 12 ms and falls slower, quicker while it is bright. */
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

/* ---- the 259's folding cells (Esqueda et al. eqs 13-18): above its threshold g a cell gives a x - b sgn(x),
 * else 0; the sum is k1 V1 + .. + k5 V5 + 5 x ---- */
static const float CA[5] = {0.8333f, 0.3768f, 0.2829f, 0.5743f, 0.2673f};
static const float CB[5] = {0.5000f, 1.1281f, 1.5446f, 1.0338f, 1.0907f};
static const float CG[5] = {0.6000f, 2.9940f, 5.4600f, 1.8000f, 4.0800f};
static const float CK[5] = {-12.000f, -27.777f, -21.428f, 17.647f, 36.363f};

/* the notes: a major pentatonic over two octaves, semitones from the root. No two clash */
static const float SCALE_SEMI[GT_DEGREES] = {0, 2, 4, 7, 9, 12, 14, 16, 19, 21};

/* ---- a voice ---- */
#define NV 4
typedef struct {
    uint32_t ph, phm, inc, incm;       /* the carrier's and modulator's phases (2^32 a turn) and steps */
    uint32_t pulse_left;               /* samples left in this strike's pulse */
    float drive_hi;                    /* this strike's LED current */
    float t_down;                      /* this note's vactrol fall, seconds */
    float fold_in;                     /* this note's volts into the folder */
    float vac;                         /* the vactrol, 0 dark .. 1 fully lit */
    float vx, vo, u1;                  /* the gate's two capacitor voltages and the last input */
    float fold_x1;                     /* the folder's last input */
    uint8_t busy;
} voice_t;
static voice_t vc[NV];

/* the hand-over: main loop -> render */
static gt_state_t cur, pend;
static volatile uint8_t pend_full;

/* the sequencer's state */
static float clk;                      /* the step clock, 0..1 a step */
static uint8_t seed_seen;
static uint32_t rng = 0x9E3779B9u;
static float walk_fold, walk_decay;    /* the smooth random walks, -1..1 */
static float gain_now;

volatile uint8_t gt_deg[GT_STEPS];
volatile uint8_t gt_on[GT_STEPS];
volatile uint8_t gt_pos;
volatile uint8_t gt_skipped;
volatile float gt_vactrol;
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

/* a new pattern: a wandering line, a rest here and there, the first step always a note */
static void pattern_new(void)
{
    int i, d = (int)(rnd() % 5u);
    for (i = 0; i < GT_STEPS; i++) {
        if (i) {
            d += (int)(rnd() % 5u) - 2;
            if (d < 0)
                d = -d;
            if (d > GT_DEGREES - 1)
                d = 2 * (GT_DEGREES - 1) - d;
        }
        gt_deg[i] = (uint8_t)d;
        gt_on[i] = (uint8_t)(i == 0 || rnd01() > 0.25f);
    }
}

void gt_pattern_set(const uint8_t *deg, const uint8_t *on)
{
    int i;
    for (i = 0; i < GT_STEPS; i++) {
        gt_deg[i] = deg[i] < GT_DEGREES ? deg[i] : 0;
        gt_on[i] = on[i] ? 1 : 0;
    }
}

void gt_init(void)
{
    int i;
    for (i = 0; i <= TN; i++)
        sint[i] = fm_sinf((float)i * (FM_TWO_PI / (float)TN));
    sint[TN] = sint[0];
    for (i = 0; i < NV; i++) {
        voice_t z = {0};
        vc[i] = z;
    }
    cur.root_hz = 220.0f;
    cur.rate = 4.0f;
    cur.strike = 0.6f;
    cur.decay = 0.5f;
    cur.res = 0.0f;
    cur.ratio = 1.0f;
    cur.index = 0.0f;
    cur.fold = 0.0f;
    cur.bloom = 0.0f;
    cur.uncert = 0.0f;
    cur.length = 8;
    cur.playing = 0;
    cur.reseed = 0;
    seed_seen = 0;
    clk = 0.999f;                      /* the first step comes at once */
    gt_pos = GT_STEPS - 1;             /* so it is step 0 */
    walk_fold = walk_decay = 0.0f;
    gain_now = 0.0f;
    pend_full = 0;
    pattern_new();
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
    int i;
    for (i = 0; i < NV; i++) {
        vc[i].vac = vc[i].vx = vc[i].vo = vc[i].u1 = vc[i].fold_x1 = 0.0f;
        vc[i].pulse_left = 0;
        vc[i].busy = 0;
    }
    cur.playing = 0;
}

/* ---- the folder ---- */
static inline float cell_F(int c, float x)   /* a cell's antiderivative, 0 below its threshold, continuous at it */
{
    float ax = fm_fabsf(x);
    return ax > CG[c] ? 0.5f * CA[c] * x * x - CB[c] * ax + 0.5f * CB[c] * CG[c] : 0.0f;
}

static inline float fold(voice_t *v, float x)   /* antialiased: the curve's mean between the last input and this */
{
    const float x1 = v->fold_x1;
    float y = 2.5f * (x + x1);         /* the direct path, 5 x averaged */
    int c;
    v->fold_x1 = x;
    for (c = 0; c < 5; c++) {
        const float g = CG[c];
        const int on = fm_fabsf(x) > g, on1 = fm_fabsf(x1) > g;
        float s;
        if (!on && !on1)
            continue;
        if (on && on1 && (x > 0.0f) == (x1 > 0.0f))   /* one piece: its mean slope, exactly */
            s = 0.5f * CA[c] * (x + x1) - (x > 0.0f ? CB[c] : -CB[c]);
        else                           /* across a corner: the samples differ by more than a hair here */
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

/* ---- the sequencer: one step ---- */
static void strike(int degree, float hardness, float fold01, float decay01)
{
    int i, pick = 0;
    float least = 2.0f;
    voice_t *v;
    const float hz = cur.root_hz * fm_exp2f(SCALE_SEMI[degree] * (1.0f / 12.0f));
    for (i = 0; i < NV; i++) {         /* the darkest voice: an idle one, else the one nearest done */
        float l = vc[i].busy ? vc[i].vac : -1.0f;
        if (l < least) {
            least = l;
            pick = i;
        }
    }
    v = &vc[pick];
    if (!v->busy) {                    /* a fresh voice starts clean */
        v->vx = v->vo = v->u1 = v->fold_x1 = 0.0f;
        v->vac = 0.0f;
    }
    v->busy = 1;
    v->inc = (uint32_t)(hz * (4294967296.0f / GT_SR) + 0.5f);
    v->incm = (uint32_t)(fm_minf(hz * cur.ratio, 20000.0f) * (4294967296.0f / GT_SR) + 0.5f);
    hardness = fm_clampf(hardness, 0.0f, 1.0f);
    v->drive_hi = 0.5f + 0.5f * hardness;
    v->pulse_left = (uint32_t)((0.003f + 0.012f * hardness) * GT_SR);   /* 3 .. 15 ms */
    v->t_down = 0.06f * fm_exp2f(fm_clampf(decay01, 0.0f, 1.0f) * 4.059f);   /* 60 ms .. 1 s */
    fold01 = fm_clampf(fold01, 0.0f, 1.0f);
    v->fold_in = 0.55f + 9.45f * fold01 * fold01;   /* volts into the folder: under its first fold .. 10 V */
    gt_strikes++;
}

static void step(void)
{
    const float u = fm_clampf(cur.uncert, 0.0f, 1.0f);
    const int len = cur.length < 1 ? 1 : cur.length > GT_STEPS ? GT_STEPS : cur.length;
    int p = gt_pos + 1;
    if (p >= len)
        p = 0;
    gt_pos = (uint8_t)p;

    /* smooth: the two walks wander a little each step */
    walk_fold = fm_clampf(0.85f * walk_fold + 0.3f * rnd11(), -1.0f, 1.0f);
    walk_decay = fm_clampf(0.85f * walk_decay + 0.3f * rnd11(), -1.0f, 1.0f);

    if (!gt_on[p]) {
        gt_skipped = 0;
        if (rnd01() < u * 0.03f) {     /* a rest may become a note */
            gt_on[p] = 1;
            gt_mutations++;
        }
        return;
    }
    /* probability: this time round it may not play */
    if (rnd01() < u * 0.3f) {
        gt_skipped = 1;
        return;
    }
    gt_skipped = 0;
    /* stepped: the note may move for good, a step or two along the set */
    if (rnd01() < u * 0.15f) {
        int d = (int)gt_deg[p] + ((rnd() & 1u) ? 1 : -1) * (1 + (int)(rnd() & 1u));
        if (d < 0)
            d = -d;
        if (d > GT_DEGREES - 1)
            d = 2 * (GT_DEGREES - 1) - d;
        gt_deg[p] = (uint8_t)d;
        gt_mutations++;
    }
    if (p && rnd01() < u * 0.03f) {    /* or fall silent for good (never the first step) */
        gt_on[p] = 0;
        gt_mutations++;
    }
    strike(gt_deg[p], cur.strike * (1.0f + u * 0.5f * rnd11()), cur.fold + u * 0.35f * walk_fold,
           cur.decay + u * 0.4f * walk_decay);
}

/* ---- the render ---- */
#define BLK 64u

static void block(int32_t *out, uint32_t k, float gain)
{
    const float h = 1.0f / GT_SR, hh = 0.5f / GT_SR;
    const float clk_inc = fm_clampf(cur.rate, 0.05f, 40.0f) * h;
    const float res = fm_clampf(cur.res, 0.0f, 0.95f);
    const float index = fm_clampf(cur.index, 0.0f, 10.0f);
    const float bloom = fm_clampf(cur.bloom, 0.0f, 1.0f) * 6.0f;   /* radians of index at full light */
    float g0 = gain_now, dg = (gain - gain_now) / (float)k, light = 0.0f;
    uint32_t j;
    int i;

    for (j = 0; j < k; j++) {
        float mix = 0.0f;
        /* the clock: a step falls on its sample */
        if (cur.playing) {
            clk += clk_inc;
            if (clk >= 1.0f) {
                clk -= 1.0f;
                step();
            }
        }
        for (i = 0; i < NV; i++) {
            voice_t *v = &vc[i];
            float drive, tau, rf, g, a1, a2, b1, b2, p, q, r, m11, m12, m21, m22, rx, ro, idet, u;
            if (!v->busy)
                continue;
            drive = v->pulse_left ? v->drive_hi : 0.0f;
            if (v->pulse_left)
                v->pulse_left--;

            /* the vactrol: up fast, down slow, both quicker while it is bright (a quick first drop, a long tail) */
            if (drive > v->vac)
                tau = 0.012f * (1.0f - 0.9f * v->vac);
            else
                tau = v->t_down * (0.15f + 0.85f * (1.0f - v->vac));
            v->vac += (drive - v->vac) * fm_minf(h / tau, 1.0f);

            /* its resistance: the LED current exponential in the light, then eq 39 */
            rf = VAC_A * fm_exp2f(-1.4f * (LOG2_IF_MIN + v->vac * LOG2_IF_SPAN)) + VAC_B;
            g = 1.0f / rf;

            /* the audio circuit (eqs 5-6), C3's derivative term folded in:
             *   dVx/dt = (b1 Vin + (b2 + b4 a a1) Vx + (b3 + b4 a a2) Vo) / (1 + b4),  b3 = b1
             *   dVo/dt = a1 Vx + a2 Vo */
            a1 = g * (1.0f / C1);
            a2 = -(g + 1.0f / R_ALPHA) * (1.0f / C1);
            b1 = g * (1.0f / C2);
            b2 = -2.0f * b1;
            if (res > 0.0f) {
                const float b4 = C3 / C2,
                            amax = (2.0f * C1 * R_ALPHA + (C2 + C3) * (R_ALPHA + rf)) / (C3 * R_ALPHA);
                const float a = res * amax, kk = 1.0f / (1.0f + b4);
                p = (b2 + b4 * a * a1) * kk;
                q = (b1 + b4 * a * a2) * kk;
                r = b1 * kk;
            } else {
                p = b2;
                q = b1;
                r = b1;
            }

            /* the FM pair, the strike's light pushing the index (bloom), then the folder */
            {
                float m = sine_at(v->phm), turns = (index + bloom * v->vac) * m * (1.0f / FM_TWO_PI);
                turns -= (float)(int32_t)turns;
                if (turns < 0.0f)
                    turns += 1.0f;
                u = 0.8f * (1.0f / 3.4f) * fold(v, v->fold_in * sine_at(v->ph + (uint32_t)(turns * 4294967040.0f)));
                v->ph += v->inc;
                v->phm += v->incm;
            }

            /* trapezoidal step: (I - hA/2) x_n = (I + hA/2) x_n-1 + (h/2) B (u_n + u_n-1) */
            m11 = 1.0f - hh * p;
            m12 = -hh * q;
            m21 = -hh * a1;
            m22 = 1.0f - hh * a2;
            rx = v->vx + hh * (p * v->vx + q * v->vo + r * (u + v->u1));
            ro = v->vo + hh * (a1 * v->vx + a2 * v->vo);
            idet = 1.0f / (m11 * m22 - m12 * m21);
            v->vx = fm_flush((m22 * rx - m12 * ro) * idet);
            v->vo = fm_flush((m11 * ro - m21 * rx) * idet);
            v->u1 = u;
            mix += v->vo;

            /* done: dark, quiet and not being struck. It rests until the next strike */
            if (!v->pulse_left && v->vac < 2e-4f && fm_fabsf(v->vo) < 1e-5f)
                v->busy = 0;
        }
        {
            float y = mix * g0 * 1.2f;
            g0 += dg;
            y = fm_tanhf(y);           /* four voices kept under full scale gently */
            out[2 * j] = out[2 * j + 1] = (int32_t)(y * 8388607.0f);
        }
    }
    for (i = 0; i < NV; i++)
        if (vc[i].busy && vc[i].vac > light)
            light = vc[i].vac;
    gain_now = gain;
    gt_vactrol = light;
}

void gt_render(int32_t *lr, uint32_t n, float gain)
{
    if (pend_full) {
        cur = pend;
        BARRIER();
        pend_full = 0;
        if (cur.reseed != seed_seen) {
            seed_seen = cur.reseed;
            rng ^= cur.seed | 1u;      /* when it was asked for: a different pattern each time */
            pattern_new();
        }
    }
    while (n) {
        uint32_t k = n > BLK ? BLK : n;
        block(lr, k, gain);
        lr += 2 * k;
        n -= k;
    }
}
