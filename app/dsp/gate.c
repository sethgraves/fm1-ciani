/* SPDX-License-Identifier: MPL-2.0
 * Copyright (C) 2026 Seth Graves; built on fm1-base by Charles Vestal */
/* The voice (gate.h). One compilation unit, -O2.
 * Step 2: the complex oscillator. Two sines, the modulator bending the carrier's phase (phase modulation, which
 * sounds as FM and stays in tune at any depth), as a Buchla 259's modulation oscillator on its principal one.
 * Step 3: the wavefolder between them, the 259's five folding cells and direct path as Esqueda, Pontynen, Valimaki
 * and Parker model it ("Virtual Analog Buchla 259 Wavefolder", DAFx 2017, eqs 13-18). Their antialiasing (BLAMP)
 * assumes a pure sine in; this one takes an FM pair, so it is antialiased by the first-order antiderivative method
 * instead, each cell's slope taken exactly where both samples sit on one piece (no small differences to lose). */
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

/* the hand-over: main loop -> render */
static gt_state_t cur, pend;
static volatile uint8_t pend_full;

/* the render's state */
static uint32_t ph;                    /* the carrier's phase, 2^32 a turn */
static uint32_t phm;                   /* the modulator's */
static float clk;                      /* the strike clock, 0..1 a period */
static uint32_t pulse_left;            /* samples left in this strike's pulse */
static float vac;                      /* the vactrol, 0 dark .. 1 fully lit */
static float vx, vo, u1;               /* the gate's two capacitor voltages and the last input */
static float fold_x1;                  /* the folder's last input */
static float gain_now;

volatile float gt_vactrol;
volatile uint32_t gt_strikes;
volatile float gt_peak;

void gt_init(void)
{
    int i;
    for (i = 0; i <= TN; i++)
        sint[i] = fm_sinf((float)i * (FM_TWO_PI / (float)TN));
    sint[TN] = sint[0];
    cur.hz = 220.0f;
    cur.rate = 2.0f;
    cur.strike = 0.6f;
    cur.decay = 0.5f;
    cur.res = 0.0f;
    cur.ratio = 1.0f;
    cur.index = 0.0f;
    cur.fold = 0.0f;
    cur.playing = 0;
    ph = phm = 0;
    clk = 0.999f;                      /* the first strike comes at once */
    pulse_left = 0;
    vac = vx = vo = u1 = fold_x1 = 0.0f;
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
    vac = vx = vo = u1 = 0.0f;
    pulse_left = 0;
    cur.playing = 0;
}

/* the 259's folding cells (Esqueda et al. eqs 13-18): above its threshold g a cell gives a x - b sgn(x), else 0;
 * the sum is k1 V1 + .. + k5 V5 + 5 x */
static const float CA[5] = {0.8333f, 0.3768f, 0.2829f, 0.5743f, 0.2673f};
static const float CB[5] = {0.5000f, 1.1281f, 1.5446f, 1.0338f, 1.0907f};
static const float CG[5] = {0.6000f, 2.9940f, 5.4600f, 1.8000f, 4.0800f};
static const float CK[5] = {-12.000f, -27.777f, -21.428f, 17.647f, 36.363f};

/* a cell's antiderivative, 0 below its threshold and continuous at it */
static inline float cell_F(int c, float x)
{
    float ax = fm_fabsf(x);
    return ax > CG[c] ? 0.5f * CA[c] * x * x - CB[c] * ax + 0.5f * CB[c] * CG[c] : 0.0f;
}

/* the folder, antialiased: the mean of its curve between the last input and this one */
static float fold(float x)
{
    const float x1 = fold_x1;
    float y = 2.5f * (x + x1);           /* the direct path, 5 x averaged */
    int c;
    fold_x1 = x;
    for (c = 0; c < 5; c++) {
        const float g = CG[c];
        const int on = fm_fabsf(x) > g, on1 = fm_fabsf(x1) > g;
        float v;
        if (!on && !on1)
            continue;
        if (on && on1 && (x > 0.0f) == (x1 > 0.0f))   /* one piece: its mean slope, exactly */
            v = 0.5f * CA[c] * (x + x1) - (x > 0.0f ? CB[c] : -CB[c]);
        else                             /* across a corner: the samples differ by more than a hair here */
            v = (cell_F(c, x) - cell_F(c, x1)) / (x - x1);
        y += CK[c] * v;
    }
    return y;
}

static inline float sine_at(uint32_t p)
{
    uint32_t ix = p >> FBITS;
    float f = (float)(p & ((1u << FBITS) - 1u)) * (1.0f / (float)(1u << FBITS));
    return sint[ix] + (sint[ix + 1] - sint[ix]) * f;
}

#define BLK 64u

static void block(int32_t *out, uint32_t k, float gain)
{
    const float h = 1.0f / GT_SR, hh = 0.5f / GT_SR;
    const float st = fm_clampf(cur.strike, 0.0f, 1.0f);
    const float drive_hi = 0.5f + 0.5f * st;                    /* the strike's LED current */
    const uint32_t pulse_n = (uint32_t)((0.003f + 0.012f * st) * GT_SR);   /* and its length: 3 .. 15 ms */
    const float t_down = 0.06f * fm_exp2f(fm_clampf(cur.decay, 0.0f, 1.0f) * 4.059f);   /* 60 ms .. 1 s */
    const float clk_inc = fm_clampf(cur.rate, 0.05f, 40.0f) * h;
    const uint32_t inc = (uint32_t)(fm_maxf(cur.hz, 0.0f) * (4294967296.0f / GT_SR) + 0.5f);
    const float res = fm_clampf(cur.res, 0.0f, 0.95f);
    const uint32_t incm = (uint32_t)(fm_maxf(cur.hz * cur.ratio, 0.0f) * (4294967296.0f / GT_SR) + 0.5f);
    const float index = fm_clampf(cur.index, 0.0f, 10.0f);
    const float fd = fm_clampf(cur.fold, 0.0f, 1.0f);
    const float drive_in = 0.55f + 9.45f * fd * fd;   /* volts into the folder: under its first fold .. 10 V */
    float g0 = gain_now, dg = (gain - gain_now) / (float)k, pk = gt_peak;
    uint32_t j;

    for (j = 0; j < k; j++) {
        float drive, tau, rf, g, a1, a2, b1, b2, b3, p, q, r, m11, m12, m21, m22, rx, ro, idet, u, y;

        /* the strike clock */
        if (cur.playing) {
            clk += clk_inc;
            if (clk >= 1.0f) {
                clk -= 1.0f;
                pulse_left = pulse_n;
                gt_strikes++;
            }
        }
        drive = pulse_left ? drive_hi : 0.0f;
        if (pulse_left)
            pulse_left--;

        /* the vactrol: up fast, down slow, both quicker while it is bright (a quick first drop, a long tail) */
        if (drive > vac)
            tau = 0.012f * (1.0f - 0.9f * vac);
        else
            tau = t_down * (0.15f + 0.85f * (1.0f - vac));
        vac += (drive - vac) * fm_minf(h / tau, 1.0f);

        /* its resistance: the LED current exponential in the light, then eq 39 */
        rf = VAC_A * fm_exp2f(-1.4f * (LOG2_IF_MIN + vac * LOG2_IF_SPAN)) + VAC_B;
        g = 1.0f / rf;

        /* the audio circuit (eqs 5-6), C3's derivative term folded in:
         *   dVx/dt = (b1 Vin + (b2 + b4 a a1) Vx + (b3 + b4 a a2) Vo) / (1 + b4)
         *   dVo/dt = a1 Vx + a2 Vo */
        a1 = g * (1.0f / C1);
        a2 = -(g + 1.0f / R_ALPHA) * (1.0f / C1);
        b1 = g * (1.0f / C2);
        b2 = -2.0f * b1;
        b3 = b1;
        if (res > 0.0f) {
            const float b4 = C3 / C2, amax = (2.0f * C1 * R_ALPHA + (C2 + C3) * (R_ALPHA + rf)) / (C3 * R_ALPHA);
            const float a = res * amax, kk = 1.0f / (1.0f + b4);
            p = (b2 + b4 * a * a1) * kk;
            q = (b3 + b4 * a * a2) * kk;
            r = b1 * kk;
        } else {
            p = b2;
            q = b3;
            r = b1;
        }

        /* the FM pair in: the modulator, then the carrier with its phase pushed by it */
        {
            float m = sine_at(phm), turns = index * m * (1.0f / FM_TWO_PI);
            turns -= (float)(int32_t)turns;
            if (turns < 0.0f)
                turns += 1.0f;
            u = 0.8f * (1.0f / 3.4f) * fold(drive_in * sine_at(ph + (uint32_t)(turns * 4294967040.0f)));
            ph += inc;
            phm += incm;
        }

        /* trapezoidal step: (I - hA/2) x_n = (I + hA/2) x_n-1 + (h/2) B (u_n + u_n-1) */
        m11 = 1.0f - hh * p;
        m12 = -hh * q;
        m21 = -hh * a1;
        m22 = 1.0f - hh * a2;
        rx = vx + hh * (p * vx + q * vo + r * (u + u1));
        ro = vo + hh * (a1 * vx + a2 * vo);
        idet = 1.0f / (m11 * m22 - m12 * m21);
        vx = fm_flush((m22 * rx - m12 * ro) * idet);
        vo = fm_flush((m11 * ro - m21 * rx) * idet);
        u1 = u;

        y = vo * g0 * 1.8f;                  /* a struck gate rarely opens all the way: made up */
        g0 += dg;
        if (fm_fabsf(y) > pk)
            pk = fm_fabsf(y);
        y = fm_tanhf(y);                     /* and kept under full scale gently */
        out[2 * j] = out[2 * j + 1] = (int32_t)(y * 8388607.0f);
    }
    gain_now = gain;
    gt_peak = pk;
    gt_vactrol = vac;
}

void gt_render(int32_t *lr, uint32_t n, float gain)
{
    if (pend_full) {
        cur = pend;
        BARRIER();
        pend_full = 0;
    }
    while (n) {
        uint32_t k = n > BLK ? BLK : n;
        block(lr, k, gain);
        lr += 2 * k;
        n -= k;
    }
}
