/* SPDX-License-Identifier: MPL-2.0
 * Copyright (C) 2026 Seth Graves; built on fm1-base by Charles Vestal */
/* The layers, their sequencers, and the voices they strike.
 *
 * A voice: an FM pair (the complex oscillator), a Buchla 259 wavefolder, then a Buchla 292 low pass gate, struck
 * by a short pulse of LED current.
 *
 * The pad (below): three held notes that glue the layers together.
 *
 * A layer: four voices (so a note rings on while the next is struck) and its own pattern, as one of the several
 * sequences a Buchla cabinet ran at once. Three layers, each with its own sound, speed and length, so they drift
 * against each other.
 *
 * A pattern: up to 16 steps, each a note from a pentatonic set (any two sound fine together) or a rest. Every layer
 * walks its pattern on one shared clock, at a simple fraction of its tempo (x1, x1/2, x1/4 ..), so the layers land on
 * one grid however their lengths drift. The keys steer it: they move every layer's root at once, as one steered a Buchla sequence
 * rather than playing it.
 *
 * The timbre moves: three slow LFOs a layer (and three on the pad), at unrelated speeds, sweep the fold and the FM
 * depth continuously, inside notes too, as a Buchla patch would have them. Each layer at its own speeds, so they
 * swell at different times.
 *
 * The Source of Uncertainty (after Buchla's 265/266): one amount a layer, 0..1, drives three kinds of chance:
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
#define GT_LAYERS 3
#define GT_STEPS 16
#define GT_DEGREES 10                  /* the pentatonic set, two octaves: 0..9 (minor or major) */

typedef struct {
    float root_hz;                     /* the pattern's root, its degree 0 */
    uint8_t ticks;                     /* the shared clock's ticks a step (GT_TICKS a beat): the layer's speed */
    float strike;                      /* 0..1: how hard (the pulse's current and length) */
    float decay;                       /* 0..1: the vactrol's fall, short and dry .. long and bouncy */
    float res;                         /* 0..1: the gate's lowpass resonance (C3 in), 0 = combo mode */
    float ratio;                       /* the modulator's pitch over the carrier's */
    float index;                       /* how hard the modulator pushes: 0 a pure sine .. 10 a growl (radians) */
    float fold;                        /* 0..1: the wavefolder, clean .. rubbery */
    float bloom;                       /* 0..1: how far a strike pushes the index up (bright at the strike) */
    float uncert;                      /* 0..1: the Source of Uncertainty */
    float level;                       /* 0..1: the layer's loudness; 0 silences it (it stops striking) */
    float hold;                        /* 0..1: how much of its step a note holds the gate open: 0 a pluck, 1 legato */
    float tone;                        /* 0..1: the layer's colour after the gates, dark .. open (a lowpass) */
    float glide;                       /* 0..1: 0 four voices, each note its own; above, one voice sliding note to note
                                        * (a lead): a small step a quick slide, a leap a longer swoop */
    float verb;                        /* 0..1: how much of it goes to the reverb (the lead's space) */
    float lfo_fold;                    /* 0..1: how far its slow LFOs sweep the fold, either way */
    float lfo_index;                   /* 0..1: how far they sweep the FM depth, as a share of it, either way */
    uint8_t moog;                      /* 1: not the Buchla voice but a lead after a Moog: two saws, slightly apart,
                                        * into a four-pole ladder lowpass. Its knobs then mean: RATIO the second
                                        * saw's interval, INDEX how far the filter opens on a note, FOLD the drive
                                        * into the filter, RES its resonance. The LFOs sweep the drive and the
                                        * filter's opening; a vibrato comes in on held notes */
    uint8_t style;                     /* GT_STYLE_*: how a new pattern is made */
    uint8_t length;                    /* steps in the pattern, 1..16 */
    uint8_t reseed;                    /* a count: when it changes, a new pattern */
    uint32_t seed;                     /* stirred into the chance when it does (the time it was asked for) */
} gt_layer_t;

/* how a layer's new patterns are made: a line that wanders (and comes home to the root), an arpeggio up and down
 * the chord, or the anchor's root, fifth and octave */
enum { GT_STYLE_LINE, GT_STYLE_ARP, GT_STYLE_ANCHOR, GT_STYLES };

#define GT_TICKS 12                    /* the shared clock's ticks a beat: x4 is 3 a step, x1/4 is 48 */

/* the pad: three held notes, an open chord on the root, the floor under everything. The root and fifth hold steady,
 * a drone; only the top note breathes, slowly, so it moves but never drops out. The same voice as the layers (FM pair, folder, gate), held open */
#define GT_PAD_VOICES 3
enum { GT_VOICING_ROOT, GT_VOICING_FIFTH, GT_VOICING_OPEN, GT_VOICING_CLOSE, GT_VOICINGS };
typedef struct {
    float root_hz;                     /* its root (the keys' root, moved by its PITCH) */
    float swell;                       /* seconds a breath takes */
    float breath;                      /* 0..1: how far each note rises and falls (0: held steady) */
    float bright;                      /* 0..1: how far the gates open */
    float ratio, index, fold, res;     /* the voice, as a layer's */
    float uncert;                      /* 0..1: the notes drift apart, the timbre wanders */
    float level;                       /* 0..1; 0 silences it */
    float tone;                        /* 0..1: its colour, dark .. open (a lowpass) */
    float verb;                        /* 0..1: how much of it goes to the reverb */
    float lfo_fold, lfo_index;         /* as a layer's */
    uint8_t voicing;                   /* GT_VOICING_* */
} gt_pad_t;

typedef struct {
    gt_layer_t layer[GT_LAYERS];
    gt_pad_t pad;
    float tempo;                       /* beats a second, the shared pulse every layer's speed is a fraction of */
    uint8_t minor;                     /* 1: the minor pentatonic, 0: the major. The same shape from another note,
                                        * so a pattern keeps its contour either way */
    uint8_t playing;                   /* 0: no new strikes (the last ones ring out) */
} gt_state_t;

void gt_init(void);
void gt_pattern_set(int layer, const uint8_t *deg, const uint8_t *on);   /* before the audio starts */
int gt_commit(const gt_state_t *s);    /* 1 taken; 0 the last is not yet taken (try again next frame) */
void gt_render(int32_t *lr, uint32_t n, float gain);   /* n stereo frames, 24-bit; gain 0..1. Stereo from the
                                                          * reverb; the voices sit in the middle */
void gt_panic(void);

/* for the screen, SAVE and the tests (written by the render) */
extern volatile uint8_t gt_deg[GT_LAYERS][GT_STEPS];   /* each step's note, 0..9 */
extern volatile uint8_t gt_on[GT_LAYERS][GT_STEPS];    /* 1 a note, 0 a rest */
extern volatile uint8_t gt_pos[GT_LAYERS];             /* the step struck last */
extern volatile uint8_t gt_skipped[GT_LAYERS];         /* 1: chance kept the last step silent */
extern volatile float gt_vactrol[GT_LAYERS];           /* each layer's brightest voice's light now, 0..1 */
extern volatile uint32_t gt_strikes;                   /* strikes since power-on, all layers */
extern volatile uint32_t gt_mutations;                 /* notes moved by chance since power-on */
extern volatile float gt_pad_light[GT_PAD_VOICES];     /* each pad note's vactrol light now, 0..1 */
