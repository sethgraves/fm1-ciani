/* SPDX-License-Identifier: MPL-2.0
 * Copyright (C) 2026 Seth Graves; built on fm1-base by Charles Vestal */
/* The voice: an FM pair (the complex oscillator, step 2), a wavefolder (step 3), then a model of the Buchla 292 low pass gate, struck on a steady pulse.
 *
 * The gate is written from Julian Parker and Stefano D'Angelo, "A Digital Model of the Buchla Lowpass-Gate"
 * (DAFx 2013): the audio circuit's state equations (their eqs 5-6) with C3's derivative folded in, so it is one
 * 2 x 2 linear system, integrated with the trapezoidal rule; the vactrol's current to resistance (their eq 39);
 * and the vactrol's sluggishness as a follower that rises in about 12 ms and falls in about 250 ms, quicker
 * while it is bright (their section 4). The strike is a short pulse of LED current, as a pinged 292.
 *
 * Threads: gt_render() runs in the audio interrupt. The main loop fills a gt_state_t and hands it over with
 * gt_commit(); the render takes it at the start of its next block. Float only, no libm (fastmath.h). */
#pragma once
#include <stdint.h>

#define GT_SR 44100.0f

typedef struct {
    float hz;                          /* the carrier's pitch */
    float ratio;                       /* the modulator's pitch over the carrier's */
    float index;                       /* how hard the modulator pushes: 0 a pure sine .. 10 a growl (radians) */
    float fold;                        /* 0..1: the wavefolder, clean .. rubbery */
    float rate;                        /* strikes a second */
    float strike;                      /* 0..1: how hard (the pulse's current and length) */
    float decay;                       /* 0..1: the vactrol's fall, short and dry .. long and bouncy */
    float res;                         /* 0..1: the gate's lowpass resonance (C3 in), 0 = combo mode */
    uint8_t playing;                   /* 0: no new strikes (the last one rings out) */
} gt_state_t;

void gt_init(void);
int gt_commit(const gt_state_t *s);    /* 1 taken; 0 the last is not yet taken (try again next frame) */
void gt_render(int32_t *lr, uint32_t n, float gain);   /* n stereo frames, 24-bit; gain 0..1 */
void gt_panic(void);

/* for the screen and the tests */
extern volatile float gt_vactrol;      /* the vactrol's light now, 0..1 */
extern volatile uint32_t gt_strikes;   /* strikes since power-on */
extern volatile float gt_peak;         /* the output's peak since last read, 0..1 of full scale */
