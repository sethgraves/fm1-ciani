/* SPDX-License-Identifier: MPL-2.0
 * Copyright (C) 2026 Seth Graves; built on fm1-base by Charles Vestal */
/* The voices and the sequencer that strikes them.
 *
 * A voice: an FM pair (the complex oscillator), a Buchla 259 wavefolder, then a Buchla 292 low pass gate, struck
 * by a short pulse of LED current. Four of them, so a note rings on while the next is struck.
 *
 * The sequencer (v2): a pattern of up to 16 steps, each a note from a pentatonic set (any two sound fine together)
 * or a rest, walked at RATE steps a second. The keys steer it: they move the whole pattern to a new root, as one
 * steered a Buchla sequence rather than playing it.
 *
 * The Source of Uncertainty (after Buchla's 265/266): one amount, 0..1, drives three kinds of chance:
 *   stepped:      a played step may move its note for good, so the pattern slowly mutates
 *   smooth:       two slow random walks lean on each note's fold and decay
 *   probability:  a step may not play this time round, and each strike lands a little harder or softer
 *
 * The gate is written from Parker and D'Angelo, "A Digital Model of the Buchla Lowpass-Gate" (DAFx 2013); the
 * folder from Esqueda, Pontynen, Valimaki and Parker, "Virtual Analog Buchla 259 Wavefolder" (DAFx 2017).
 *
 * Threads: gt_render() runs in the audio interrupt. The main loop fills a gt_state_t and hands it over with
 * gt_commit(); the render takes it at the start of its next block. Float only, no libm (fastmath.h). */
#pragma once
#include <stdint.h>

#define GT_SR 44100.0f
#define GT_STEPS 16
#define GT_DEGREES 10                  /* the pentatonic set, two octaves: 0..9 */

typedef struct {
    float root_hz;                     /* the pattern's root, its degree 0 */
    float rate;                        /* steps a second */
    float strike;                      /* 0..1: how hard (the pulse's current and length) */
    float decay;                       /* 0..1: the vactrol's fall, short and dry .. long and bouncy */
    float res;                         /* 0..1: the gate's lowpass resonance (C3 in), 0 = combo mode */
    float ratio;                       /* the modulator's pitch over the carrier's */
    float index;                       /* how hard the modulator pushes: 0 a pure sine .. 10 a growl (radians) */
    float fold;                        /* 0..1: the wavefolder, clean .. rubbery */
    float bloom;                       /* 0..1: how far a strike pushes the index up (bright at the strike) */
    float uncert;                      /* 0..1: the Source of Uncertainty */
    uint8_t length;                    /* steps in the pattern, 1..16 */
    uint8_t playing;                   /* 0: no new strikes (the last ones ring out) */
    uint8_t reseed;                    /* a count: when it changes, a new pattern */
    uint32_t seed;                     /* stirred into the chance when it does (the time it was asked for) */
} gt_state_t;

void gt_init(void);
void gt_pattern_set(const uint8_t *deg, const uint8_t *on);   /* before the audio starts (a saved pattern) */
int gt_commit(const gt_state_t *s);    /* 1 taken; 0 the last is not yet taken (try again next frame) */
void gt_render(int32_t *lr, uint32_t n, float gain);   /* n stereo frames, 24-bit; gain 0..1 */
void gt_panic(void);

/* for the screen, SAVE and the tests (written by the render) */
extern volatile uint8_t gt_deg[GT_STEPS];   /* each step's note, 0..9 */
extern volatile uint8_t gt_on[GT_STEPS];    /* 1 a note, 0 a rest */
extern volatile uint8_t gt_pos;             /* the step struck last */
extern volatile uint8_t gt_skipped;         /* 1: chance kept the last step silent */
extern volatile float gt_vactrol;           /* the brightest voice's light now, 0..1 */
extern volatile uint32_t gt_strikes;        /* strikes since power-on */
extern volatile uint32_t gt_mutations;      /* notes moved by chance since power-on */
