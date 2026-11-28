/* SPDX-License-Identifier: MPL-2.0
 * Copyright (C) 2026 Seth Graves; built on fm1-base by Charles Vestal */
/* CIANI (working name), v2: three layers and a pad. The layers are as the several sequences a Buchla cabinet ran at once. Each layer is four
 * Buchla-style voices (dsp/gate.c: an FM pair, a 259 wavefolder, a 292 low pass gate) struck by its own pattern,
 * which the Source of Uncertainty keeps changing. The keys steer: they move every layer to a new root together,
 * they do not play notes. Each layer has a role built in: A the arpeggio, B the bass, C the lead (held notes,
 * sliding between them, in a reverb). The pad holds an open chord on the root under them, breathing slowly.
 *
 *   PLAY        the layers on / off (the last notes ring out)
 *   ALGO        what to edit: layer A, B or C, or P, the pad        PRESET      the tempo, shared by every layer
 *   SEQ         a new pattern for that layer
 *   KEYS        move everything to that key            OCT - / +   move it an octave
 *               a key with the one three above it: there, and minor; with the one four above: there, and major
 *   SELECT      the page, 1 to 3, for the layer being edited:
 *     1  K1 PITCH   the layer's pitch from the root     K2 SPEED    its steps against the tempo: 1/4 .. 4
 *        K3 STRIKE  how hard each note hits the gate    K4 DECAY    the vactrol's fall, short to long
 *     2  K1 RATIO   the modulator's pitch over the carrier's       K2 INDEX  how hard the modulator pushes
 *        K3 FOLD    the wavefolder                      K4 RES      the gate's lowpass resonance (0: combo mode)
 *     3  K1 LENGTH  steps in the pattern                K2 UNCERT   the Source of Uncertainty
 *        K3 BLOOM   how much a strike brightens its note             K4 LEVEL  the layer's loudness (0: off)
 *   the pad's pages:  1 PITCH, SWELL (seconds a breath), BREATH (how far each note rises and falls), BRIGHT
 *                     2 RATIO, INDEX, FOLD, RES as a layer's      3 VOICING (the chord), UNCERT (drift), LEVEL
 *   MASTER      volume                                  SAVE        keeps it all, the patterns too
 *
 * Part of the unity build (device/unity.c, host/plat_host.c), after the platform: gfx.c and announce.c are in scope. */
#include "fastmath.h"
#include "gate.h"

/* --------------------------------------------------------------- settings --- */
#define SET_MAGIC 0x4349410Cu            /* "CIA" 12: new defaults, so an older save makes way for them */
#define ROOT_LO 33                       /* A1 */
#define ROOT_HI 81                       /* A5 */
typedef struct {
    int8_t pitch;                        /* PITCH: semitones from the root, -24 .. +24 */
    uint8_t speed;                       /* SPEED: a place in SPEEDS */
    uint8_t strike;                      /* STRIKE: 0 .. 100 */
    uint8_t decay;                       /* DECAY: 0 .. 100 */
    uint8_t ratio;                       /* RATIO: a place in RATIOS */
    uint8_t index;                       /* INDEX: 0 .. 100 */
    uint8_t fold;                        /* FOLD: 0 .. 100 */
    uint8_t res;                         /* RES: 0 .. 100 */
    uint8_t length;                      /* LENGTH: 1 .. 16 */
    uint8_t uncert;                      /* UNCERT: 0 .. 100 */
    uint8_t bloom;                       /* BLOOM: 0 .. 100 */
    uint8_t level;                       /* LEVEL: 0 .. 100 */
    uint8_t deg[GT_STEPS];               /* the pattern, as saved */
    uint8_t on[GT_STEPS];
} layer_set_t;
typedef struct {
    int8_t pitch;                        /* PITCH: semitones from the root, -24 .. +24 */
    uint8_t swell;                       /* SWELL: seconds a breath, 2 .. 60 */
    uint8_t breath;                      /* BREATH: 0 .. 100 */
    uint8_t bright;                      /* BRIGHT: 0 .. 100 */
    uint8_t ratio;                       /* RATIO: a place in RATIOS */
    uint8_t index;                       /* INDEX: 0 .. 100 */
    uint8_t fold;                        /* FOLD: 0 .. 100 */
    uint8_t res;                         /* RES: 0 .. 100 */
    uint8_t voicing;                     /* VOICING: GT_VOICING_* */
    uint8_t uncert;                      /* UNCERT: 0 .. 100 */
    uint8_t level;                       /* LEVEL: 0 .. 100 */
    uint8_t pad;
} pad_set_t;
typedef struct {
    uint32_t magic;
    uint8_t root;                        /* a MIDI note, ROOT_LO .. ROOT_HI: what the keys steer */
    uint8_t playing;
    uint8_t tempo;                       /* TEMPO: tenths of a beat a second, 2 .. 120 */
    uint8_t minor;                       /* 1 minor, 0 major: set from the keys */
    layer_set_t ly[GT_LAYERS];
    pad_set_t pad;
} settings_t;
static settings_t set;
static uint8_t set_dirty;

/* the modulator's pitch over the carrier's: whole and half numbers ring in tune (harmonic), the others clang
 * (inharmonic, bell and metal). In hundredths, for the screen */
static const uint16_t RATIOS[] = {50, 75, 100, 125, 141, 150, 175, 200, 250, 276, 300, 317, 350, 400, 500, 700};
#define N_RATIOS ((int32_t)(sizeof RATIOS / sizeof RATIOS[0]))

/* a layer's speed against the tempo: the shared clock's ticks a step (GT_TICKS a beat), and how it reads */
static const uint8_t SPEED_TICKS[] = {48, 36, 24, 18, 12, 8, 6, 4, 3};
static const char *const SPEED_TEXT[] = {"1/4", "1/3", "1/2", "2/3", "1", "3/2", "2", "3", "4"};
#define N_SPEEDS ((int32_t)(sizeof SPEED_TICKS / sizeof SPEED_TICKS[0]))

/* each layer's role, built in rather than more knobs: how its patterns are made, how long its notes hold, its
 * colour, whether it slides between notes, and how much of it goes to the reverb.
 *   A  the arpeggio: up and down the chord, quick and round, the middle
 *   B  the bass: root, fifth and octave, dark and warm, held a little
 *   C  the lead, after a space Moog: two saws a hair apart into a ladder filter that opens on each note, held,
 *      sliding between notes (a leap a longer swoop), a vibrato coming in on held notes, in the reverb so it
 *      stands apart. On it RATIO is the second saw's interval, INDEX the filter's opening, FOLD its drive
 * and each with its slow LFOs sweeping the fold and the FM depth: the lead and the arpeggio deepest, the bass gently */
typedef struct {
    uint8_t style;
    float hold, tone, glide, verb;
    float lfo_fold, lfo_index;           /* how far its slow LFOs sweep the fold and the FM depth */
    uint8_t moog;                        /* the lead's own voice: saws into a ladder (gate.h) */
} role_t;
static const role_t ROLE[GT_LAYERS] = {
    {GT_STYLE_ARP, 0.10f, 0.55f, 0.0f, 0.0f, 0.28f, 0.6f, 0},
    {GT_STYLE_ANCHOR, 0.35f, 0.30f, 0.0f, 0.0f, 0.12f, 0.4f, 0},
    {GT_STYLE_LINE, 0.85f, 0.70f, 0.30f, 0.55f, 0.15f, 0.35f, 1},
};
#define PAD_TONE 0.62f                   /* the pad open enough that its upper harmonics carry it through */
#define PAD_LFO_FOLD 0.25f               /* its slow LFOs on the fold and the FM depth */
#define PAD_LFO_INDEX 0.5f
#ifndef PAD_VERB
#define PAD_VERB 0.30f                   /* how much of the pad goes to the reverb */
#endif

/* the three layers to start from, on one slow tempo: A the arpeggio at twice the tempo, soft FM, little tail; B the
 * bass at half, near-sine, long; C the lead an octave up at half, held and resonant (RES 45), a little fold for an
 * edge. Their lengths (8, 5, 7) never line up, so together they keep shifting, but always on one grid */
static const layer_set_t LAYER_DEFAULT[GT_LAYERS] = {
    {0, 6, 45, 50, 2, 16, 18, 0, 8, 10, 30, 70, {0}, {0}},
    {-12, 2, 65, 80, 2, 10, 8, 0, 5, 0, 15, 90, {0}, {0}},
    {12, 2, 55, 75, 2, 45, 15, 35, 7, 30, 40, 38, {0}, {0}},
};

/* the pad to start from: an octave under the root, an open chord, a slow breath, warm and present under the layers */
static const pad_set_t PAD_DEFAULT = {-12, 16, 45, 40, 2, 16, 14, 0, GT_VOICING_OPEN, 30, 85, 0};
static const char *const VOICING_TEXT[GT_VOICINGS] = {"OCTAVES", "FIFTH", "OPEN", "CLOSE"};

static void settings_defaults(void)
{
    int l;
    set.magic = SET_MAGIC;
    set.root = 57;                       /* A3 */
    set.playing = 1;
    set.tempo = 24;
    set.minor = 1;
    for (l = 0; l < GT_LAYERS; l++)
        set.ly[l] = LAYER_DEFAULT[l];
    set.pad = PAD_DEFAULT;
}

static int settings_ok(void)
{
    int i, l;
    const pad_set_t *pd = &set.pad;
    if (pd->pitch < -24 || pd->pitch > 24 || pd->swell < 2 || pd->swell > 60 || pd->breath > 100 || pd->bright > 100 ||
        pd->ratio >= N_RATIOS || pd->index > 100 || pd->fold > 100 || pd->res > 100 || pd->voicing >= GT_VOICINGS ||
        pd->uncert > 100 || pd->level > 100)
        return 0;
    if (set.magic != SET_MAGIC || set.root < ROOT_LO || set.root > ROOT_HI || set.playing > 1 || set.tempo < 2 ||
        set.tempo > 120 || set.minor > 1)
        return 0;
    for (l = 0; l < GT_LAYERS; l++) {
        const layer_set_t *y = &set.ly[l];
        if (y->pitch < -24 || y->pitch > 24 || y->speed >= N_SPEEDS || y->strike > 100 || y->decay > 100 ||
            y->ratio >= N_RATIOS || y->index > 100 || y->fold > 100 || y->res > 100 || y->length < 1 ||
            y->length > GT_STEPS || y->uncert > 100 || y->bloom > 100 || y->level > 100)
            return 0;
        for (i = 0; i < GT_STEPS; i++)
            if (y->deg[i] >= GT_DEGREES || y->on[i] > 1)
                return 0;
    }
    return 1;
}

/* -------------------------------------------------------------- the voice --- */
static gt_state_t st;
static uint8_t st_dirty;

static int32_t layer_note(int l) { return (int32_t)set.root + set.ly[l].pitch; }

static void voice_update(void)
{
    int l;
    for (l = 0; l < GT_LAYERS; l++) {
        const layer_set_t *y = &set.ly[l];
        gt_layer_t *c = &st.layer[l];
        float x = (float)y->index * 0.01f;
        c->root_hz = 440.0f * fm_exp2f(((float)layer_note(l) - 69.0f) * (1.0f / 12.0f));
        c->ticks = SPEED_TICKS[y->speed];
        c->strike = (float)y->strike * 0.01f;
        c->decay = (float)y->decay * 0.01f;
        c->ratio = (float)RATIOS[y->ratio] * 0.01f;
        c->index = 10.0f * x * x;        /* fine at the gentle end, where most of the sweetness is */
        c->fold = (float)y->fold * 0.01f;
        c->res = (float)y->res * 0.01f;
        c->length = y->length;
        c->uncert = (float)y->uncert * 0.01f;
        c->bloom = (float)y->bloom * 0.01f;
        c->level = (float)y->level * 0.01f;
        c->style = ROLE[l].style;
        c->hold = ROLE[l].hold;
        c->tone = ROLE[l].tone;
        c->glide = ROLE[l].glide;
        c->verb = ROLE[l].verb;
        c->lfo_fold = ROLE[l].lfo_fold;
        c->lfo_index = ROLE[l].lfo_index;
        c->moog = ROLE[l].moog;
    }
    {
        const pad_set_t *pd = &set.pad;
        gt_pad_t *c = &st.pad;
        float x = (float)pd->index * 0.01f;
        c->root_hz = 440.0f * fm_exp2f(((float)set.root + (float)pd->pitch - 69.0f) * (1.0f / 12.0f));
        c->swell = (float)pd->swell;
        c->breath = (float)pd->breath * 0.01f;
        c->bright = (float)pd->bright * 0.01f;
        c->ratio = (float)RATIOS[pd->ratio] * 0.01f;
        c->index = 10.0f * x * x;
        c->fold = (float)pd->fold * 0.01f;
        c->res = (float)pd->res * 0.01f;
        c->voicing = pd->voicing;
        c->uncert = (float)pd->uncert * 0.01f;
        c->level = (float)pd->level * 0.01f;
        c->tone = PAD_TONE;
        c->verb = PAD_VERB;
        c->lfo_fold = PAD_LFO_FOLD;
        c->lfo_index = PAD_LFO_INDEX;
    }
    st.tempo = (float)set.tempo * 0.1f;
    st.minor = set.minor;
    st.playing = set.playing;
    st_dirty = 1;
}

static void voice_push(void)
{
    if (st_dirty && gt_commit(&st))
        st_dirty = 0;
}

void app_init(void)
{
    int l;
    gt_init();
    if (plat_store_load(OBJ_SETTINGS, &set, sizeof set) == (int)sizeof set && settings_ok()) {
        for (l = 0; l < GT_LAYERS; l++)
            gt_pattern_set(l, set.ly[l].deg, set.ly[l].on);
    } else {
        settings_defaults();
        for (l = 0; l < GT_LAYERS; l++) {   /* new patterns on a first power-on */
            st.layer[l].seed = plat_ms() ^ (0x2545F491u * (uint32_t)(l + 1));
            st.layer[l].reseed = 1;
        }
    }
    voice_update();
    voice_push();
}

/* MIDI in steers too: a note-on moves everything to that note, as a key does */
static volatile uint8_t midi_root, midi_root_new;

void app_render(int32_t *lr, uint32_t n, uint32_t master_q12)
{
    uint32_t pkt;
    int port;
    while (plat_midi_in(&pkt, &port)) {
        uint32_t s = (pkt >> 8) & 0xF0u, d1 = (pkt >> 16) & 0x7Fu, d2 = (pkt >> 24) & 0x7Fu;
        if (s == 0x90u && d2) {
            midi_root = (uint8_t)d1;
            midi_root_new = 1;
        }
    }
    gt_render(lr, n, (float)master_q12 * (1.0f / 4096.0f));
}

void app_panic(void) { gt_panic(); }

/* -------------------------------------------------------------- text --- */
static void text_cat(char *d, const char *s)
{
    while (*d)
        d++;
    while (*s)
        *d++ = *s++;
    *d = 0;
}

static void int_text(int32_t v, char *b, int plus)
{
    char t[12];
    int n = 0;
    uint32_t u = (uint32_t)(v < 0 ? -v : v);
    do
        t[n++] = (char)('0' + u % 10u);
    while ((u /= 10u) && n < 11);
    if (v < 0)
        *b++ = '-';
    else if (plus && v > 0)
        *b++ = '+';
    while (n)
        *b++ = t[--n];
    *b = 0;
}

static const char *const NOTE[12] = {"C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"};
static void note_text(int32_t m, char *b)   /* "A3", "C#4" */
{
    char o[8];
    if (m < 0)
        m = 0;
    b[0] = 0;
    text_cat(b, NOTE[m % 12]);
    int_text(m / 12 - 1, o, 0);
    text_cat(b, o);
}

#define PAD_EDIT GT_LAYERS               /* ui.layer for the pad */
#define N_EDIT (GT_LAYERS + 1)
static const char *const LAYER_NAME[N_EDIT] = {"A", "B", "C", "P"};

/* --------------------------------------------------------------------- UI --- */
static struct {
    char msg[2][28];
    uint32_t msg_until;
    uint32_t btn, keys;
    uint8_t redraw;
    uint8_t page;
    uint8_t layer;                       /* the one being edited: 0..2 a layer, PAD_EDIT the pad */
} ui;

void app_say(const char *a, const char *b)
{
    uint32_t i;
    char t[64];
    for (i = 0; i < 27u && a && a[i]; i++)
        ui.msg[0][i] = a[i];
    ui.msg[0][i] = 0;
    for (i = 0; i < 27u && b && b[i]; i++)
        ui.msg[1][i] = b[i];
    ui.msg[1][i] = 0;
    ui.msg_until = plat_ms() + 1300u;
    ui.redraw = 1;
    if (ann_on()) {
        t[0] = 0;
        text_cat(t, ui.msg[0]);
        if (ui.msg[1][0]) {
            text_cat(t, " ");
            text_cat(t, ui.msg[1]);
        }
        ann_say(t, 0, ANN_NOW);
    }
}

#define NPAGES 3
static const char *const KNOB_NAME[NPAGES * 4] = {"PITCH", "SPEED", "STRIKE", "DECAY", "RATIO", "INDEX",
                                                  "FOLD",  "RES",  "LENGTH", "UNCERT", "BLOOM", "LEVEL"};
static const char *const PAD_KNOB_NAME[NPAGES * 4] = {"PITCH", "SWELL", "BREATH",  "BRIGHT", "RATIO", "INDEX",
                                                      "FOLD",  "RES",   "VOICING", "UNCERT", "",      "LEVEL"};
static const char *knob_name(int k) { return ui.layer == PAD_EDIT ? PAD_KNOB_NAME[k] : KNOB_NAME[k]; }

static void pad_knob_text(int k, char *t)
{
    const pad_set_t *pd = &set.pad;
    char u[8];
    t[0] = 0;
    switch (k) {
    case 0:
        note_text((int32_t)set.root + pd->pitch, t);
        break;
    case 1:
        int_text(pd->swell, t, 0);
        text_cat(t, "S");
        break;
    case 2:
        int_text(pd->breath, t, 0);
        break;
    case 3:
        int_text(pd->bright, t, 0);
        break;
    case 4:
        int_text(RATIOS[pd->ratio] / 100, t, 0);
        text_cat(t, ".");
        int_text(RATIOS[pd->ratio] % 100 / 10, u, 0);
        text_cat(t, u);
        int_text(RATIOS[pd->ratio] % 10, u, 0);
        text_cat(t, u);
        break;
    case 5:
        int_text(pd->index, t, 0);
        break;
    case 6:
        int_text(pd->fold, t, 0);
        break;
    case 7:
        int_text(pd->res, t, 0);
        break;
    case 8:
        text_cat(t, VOICING_TEXT[pd->voicing]);
        break;
    case 9:
        int_text(pd->uncert, t, 0);
        break;
    case 11:
        int_text(pd->level, t, 0);
        break;
    default:
        break;
    }
}

static int pad_knob_turn(int k, int32_t e)   /* 0: no knob there */
{
    pad_set_t *pd = &set.pad;
    switch (k) {
    case 0:
        pd->pitch = (int8_t)clamp((int32_t)pd->pitch + e, -24, 24);
        break;
    case 1:
        pd->swell = (uint8_t)clamp((int32_t)pd->swell + e, 2, 60);
        break;
    case 2:
        pd->breath = (uint8_t)clamp((int32_t)pd->breath + e * 2, 0, 100);
        break;
    case 3:
        pd->bright = (uint8_t)clamp((int32_t)pd->bright + e * 2, 0, 100);
        break;
    case 4:
        pd->ratio = (uint8_t)clamp((int32_t)pd->ratio + e, 0, N_RATIOS - 1);
        break;
    case 5:
        pd->index = (uint8_t)clamp((int32_t)pd->index + e * 2, 0, 100);
        break;
    case 6:
        pd->fold = (uint8_t)clamp((int32_t)pd->fold + e * 2, 0, 100);
        break;
    case 7:
        pd->res = (uint8_t)clamp((int32_t)pd->res + e * 2, 0, 100);
        break;
    case 8:
        pd->voicing = (uint8_t)clamp((int32_t)pd->voicing + (e > 0 ? 1 : -1), 0, GT_VOICINGS - 1);
        break;
    case 9:
        pd->uncert = (uint8_t)clamp((int32_t)pd->uncert + e * 2, 0, 100);
        break;
    case 11:
        pd->level = (uint8_t)clamp((int32_t)pd->level + e * 2, 0, 100);
        break;
    default:
        return 0;
    }
    return 1;
}

static void knob_text(int k, char *t)
{
    const layer_set_t *y = &set.ly[ui.layer < GT_LAYERS ? ui.layer : 0];
    char u[8];
    t[0] = 0;
    if (ui.layer == PAD_EDIT) {
        pad_knob_text(k, t);
        return;
    }
    switch (k) {
    case 0:
        note_text(layer_note(ui.layer), t);
        break;
    case 1:
        text_cat(t, SPEED_TEXT[y->speed]);
        break;
    case 2:
        int_text(y->strike, t, 0);
        break;
    case 3:
        int_text(y->decay, t, 0);
        break;
    case 4:                              /* "2.76" */
        int_text(RATIOS[y->ratio] / 100, t, 0);
        text_cat(t, ".");
        int_text(RATIOS[y->ratio] % 100 / 10, u, 0);
        text_cat(t, u);
        int_text(RATIOS[y->ratio] % 10, u, 0);
        text_cat(t, u);
        break;
    case 5:
        int_text(y->index, t, 0);
        break;
    case 6:
        int_text(y->fold, t, 0);
        break;
    case 7:
        int_text(y->res, t, 0);
        break;
    case 8:
        int_text(y->length, t, 0);
        break;
    case 9:
        int_text(y->uncert, t, 0);
        break;
    case 10:
        int_text(y->bloom, t, 0);
        break;
    case 11:
        int_text(y->level, t, 0);
        break;
    default:
        break;
    }
}

static void knob_turn(int k, int32_t e)
{
    layer_set_t *y = &set.ly[ui.layer < GT_LAYERS ? ui.layer : 0];
    char t[16];
    if (ui.layer == PAD_EDIT) {
        if (!pad_knob_turn(k, e))
            return;
        set_dirty = 1;
        voice_update();
        knob_text(k, t);
        app_say(knob_name(k), t);
        return;
    }
    switch (k) {
    case 0:
        y->pitch = (int8_t)clamp((int32_t)y->pitch + e, -24, 24);
        break;
    case 1:
        y->speed = (uint8_t)clamp((int32_t)y->speed + e, 0, N_SPEEDS - 1);
        break;
    case 2:
        y->strike = (uint8_t)clamp((int32_t)y->strike + e * 2, 0, 100);
        break;
    case 3:
        y->decay = (uint8_t)clamp((int32_t)y->decay + e * 2, 0, 100);
        break;
    case 4:
        y->ratio = (uint8_t)clamp((int32_t)y->ratio + e, 0, N_RATIOS - 1);
        break;
    case 5:
        y->index = (uint8_t)clamp((int32_t)y->index + e * 2, 0, 100);
        break;
    case 6:
        y->fold = (uint8_t)clamp((int32_t)y->fold + e * 2, 0, 100);
        break;
    case 7:
        y->res = (uint8_t)clamp((int32_t)y->res + e * 2, 0, 100);
        break;
    case 8:
        y->length = (uint8_t)clamp((int32_t)y->length + e, 1, GT_STEPS);
        break;
    case 9:
        y->uncert = (uint8_t)clamp((int32_t)y->uncert + e * 2, 0, 100);
        break;
    case 10:
        y->bloom = (uint8_t)clamp((int32_t)y->bloom + e * 2, 0, 100);
        break;
    case 11:
        y->level = (uint8_t)clamp((int32_t)y->level + e * 2, 0, 100);
        break;
    default:
        return;
    }
    set_dirty = 1;
    voice_update();
    knob_text(k, t);
    app_say(knob_name(k), t);
}

static void tempo_text(char *t)          /* "4.0" */
{
    char u[8];
    t[0] = 0;
    int_text(set.tempo / 10, t, 0);
    text_cat(t, ".");
    int_text(set.tempo % 10, u, 0);
    text_cat(t, u);
}

/* everything to a new root; mood: 1 minor, 0 major, -1 as it is */
static void steer(int32_t note, int mood)
{
    char t[16];
    note = clamp(note, ROOT_LO, ROOT_HI);
    if (note == set.root && (mood < 0 || mood == set.minor))
        return;
    set.root = (uint8_t)note;
    if (mood >= 0)
        set.minor = (uint8_t)mood;
    set_dirty = 1;
    voice_update();
    note_text(set.root, t);
    text_cat(t, set.minor ? " MINOR" : " MAJOR");
    app_say("ROOT", t);
}

/* the keys held: the lowest is where to go; one three above it as well says minor, four above says major */
static void steer_keys(uint32_t keys)
{
    int32_t lo = -1, k;
    int mood = -1;
    for (k = 0; k < NKEYS; k++)
        if (keys & (1u << k)) {
            lo = k;
            break;
        }
    if (lo < 0)
        return;
    if (lo + 3 < NKEYS && (keys & (1u << (lo + 3))))
        mood = 1;
    else if (lo + 4 < NKEYS && (keys & (1u << (lo + 4))))
        mood = 0;
    steer(53 + lo, mood);                /* F3 is key 0 */
}

static void speak(void)
{
    char t[64];
    if (ann_on() && ann_where()) {
        t[0] = 0;
        text_cat(t, APP_NAME);
        text_cat(t, set.playing ? ". PLAYING" : ". STOPPED");
        ann_say(t, 0, ANN_NOW);
    }
    ann_tick(plat_ms());
}

static void input(void)
{
    uint32_t btn = plat_buttons(), keys = plat_keys(), k;
    int32_t e;
    for (k = 0; k < NB; k++) {
        uint32_t bit = 1u << k;
        if (!(btn & bit) || (ui.btn & bit))
            continue;
        if (k == B_PLAY) {
            set.playing = (uint8_t)!set.playing;
            set_dirty = 1;
            voice_update();
            app_say(set.playing ? "PLAY" : "STOP", "");
        } else if (k == B_SEQ && ui.layer == PAD_EDIT) {
            app_say("THE PAD", "HAS NO PATTERN");
        } else if (k == B_SEQ) {
            gt_layer_t *c = &st.layer[ui.layer];
            c->reseed++;
            c->seed = plat_ms() * 2654435761u ^ gt_strikes;
            set_dirty = 1;
            st_dirty = 1;
            app_say("NEW PATTERN", LAYER_NAME[ui.layer]);
        } else if (k == B_OCTDN) {
            steer((int32_t)set.root - 12, -1);
        } else if (k == B_OCTUP) {
            steer((int32_t)set.root + 12, -1);
        } else if (k == B_SAVE) {
            int i, l;
            for (l = 0; l < GT_LAYERS; l++)
                for (i = 0; i < GT_STEPS; i++) {
                    set.ly[l].deg[i] = gt_deg[l][i];
                    set.ly[l].on[i] = gt_on[l][i];
                }
            if (plat_store_save(OBJ_SETTINGS, &set, sizeof set) == 0) {
                set_dirty = 0;
                app_say("SAVED", "");
            } else {
                app_say("SAVE", "FAILED");
            }
        }
    }
    if (keys & ~ui.keys)                 /* a key pressed: steer by all the keys held now */
        steer_keys(keys);
    ui.keys = keys;
    if (midi_root_new) {
        midi_root_new = 0;
        steer(midi_root, -1);
    }
    if ((e = plat_enc(EN_ALGO)) != 0) {
        ui.layer = (uint8_t)clamp((int32_t)ui.layer + (e > 0 ? 1 : -1), 0, N_EDIT - 1);
        if (ui.layer == PAD_EDIT)
            app_say("PAD", "");
        else
            app_say("LAYER", LAYER_NAME[ui.layer]);
    }
    if ((e = plat_enc(EN_PRESET)) != 0) {
        char t[8];
        set.tempo = (uint8_t)clamp((int32_t)set.tempo + e, 2, 120);
        set_dirty = 1;
        voice_update();
        tempo_text(t);
        app_say("TEMPO", t);
    }
    if ((e = plat_enc(EN_SELECT)) != 0) {
        char t[12];
        ui.page = (uint8_t)clamp((int32_t)ui.page + (e > 0 ? 1 : -1), 0, NPAGES - 1);
        t[0] = 0;
        text_cat(t, "PAGE ");
        int_text(ui.page + 1, t + 5, 0);
        app_say(t, "");
    }
    if ((e = plat_enc(EN_K1)) != 0)
        knob_turn(ui.page * 4 + 0, e);
    if ((e = plat_enc(EN_K2)) != 0)
        knob_turn(ui.page * 4 + 1, e);
    if ((e = plat_enc(EN_K3)) != 0)
        knob_turn(ui.page * 4 + 2, e);
    if ((e = plat_enc(EN_K4)) != 0)
        knob_turn(ui.page * 4 + 3, e);
    if (btn != ui.btn)
        ui.redraw = 1;
    ui.btn = btn;
    plat_glow(1);
    plat_leds((set.playing ? 1u << B_PLAY : 0u) | (set_dirty ? 1u << B_SAVE : 0u) | (1u << B_SEQ), 0);
    voice_push();
}

void app_input_only(void) { input(); }

/* ------------------------------------------------------------- the look --- */
/* warm on black: the vactrols' lamps. The platform's five steps (gfx.c), the hue in the two brightest */
static const uint16_t CPAL[5] = {RGB(52, 40, 30), RGB(110, 90, 70), RGB(196, 178, 156), RGB(255, 170, 80),
                                 RGB(255, 120, 40)};
static void palette_ciani(void)
{
    int k;
    for (k = 0; k < 5; k++)
        pal[k] = CPAL[k];
}

/* a lamp: a disc whose light is a layer's brightest vactrol, a soft halo around it; a quiet layer's dimmer */
static void draw_lamp(int32_t cx, int32_t cy, float v, float level)
{
    int32_t x, y;
    const int32_t R = 27, r = 10;
    float k = fm_sqrtf(fm_clampf(v * (0.3f + 0.7f * level), 0.0f, 1.0f));   /* the eye: a dim lamp still shows */
    for (y = -R; y <= R; y++) {
        for (x = -R; x <= R; x++) {
            float d2 = (float)(x * x + y * y), f;
            if (d2 > (float)(R * R))
                continue;
            if (d2 <= (float)(r * r))
                f = (level > 0.0f ? 0.12f : 0.05f) + 0.88f * k;   /* never quite black: you can see it is there */
            else
                f = k * 0.55f / (1.0f + (d2 - (float)(r * r)) * (1.0f / 90.0f));
            if (f > 0.02f)
                cv_pset(cx + x, cy + y, RGB((uint32_t)fm_minf(255.0f * f, 255.0f), (uint32_t)fm_minf(150.0f * f, 255.0f),
                                            (uint32_t)fm_minf(60.0f * f, 255.0f)));
        }
    }
}

/* a layer's pattern: a column a step, its note as height; a rest a dot; the step struck last lit */
static void draw_pattern(int l, int32_t y0, int32_t h)
{
    int32_t i;
    const int32_t w = 14, x0 = (240 - GT_STEPS * w) / 2;
    for (i = 0; i < GT_STEPS; i++) {
        int32_t x = x0 + i * w;
        uint16_t c;
        if (i >= set.ly[l].length) {
            cv_rect(x + 5, y0 + h - 2, 3, 2, C_LINE);
            continue;
        }
        c = i == gt_pos[l] ? (gt_skipped[l] ? C_DIM : C_HI) : C_GRAY;
        if (gt_on[l][i]) {
            int32_t bh = 4 + (int32_t)gt_deg[l][i] * (h - 4) / (GT_DEGREES - 1);
            cv_rect(x + 3, y0 + h - bh, 8, bh, c);
        } else {
            cv_rect(x + 5, y0 + h - 4, 4, 4, i == gt_pos[l] ? C_DIM : C_LINE);
        }
    }
}

/* the pad's three notes: a column each, as tall as its gate is open, and the chord's name */
static void draw_pad(int32_t y0, int32_t h)
{
    int32_t i;
    for (i = 0; i < GT_PAD_VOICES; i++) {
        int32_t x = 84 + i * 28, bh = 2 + (int32_t)(fm_clampf(gt_pad_light[i], 0.0f, 1.0f) * (float)(h - 2));
        cv_rect(x, y0, 16, h, C_LINE);
        cv_rect(x, y0 + h - bh, 16, bh, C_HI);
    }
    cv_text(8, y0 + h - 12, &FONT_XS, VOICING_TEXT[set.pad.voicing], C_DIM);
}

void app_splash(void)
{
    palette_ciani();
    lcd_fill(0, 0, 240, 240, C_BLACK);
}

static void draw(void)
{
    char t[32], nm[12];
    int32_t i, l;
    uint32_t now = plat_ms();

    /* header */
    cv_begin(240, 30, C_BLACK);
    if (now < ui.msg_until) {
        int32_t x = cv_text(8, 6, &FONT_B, ui.msg[0], C_WHITE);
        cv_text(x + 8, 6, &FONT_B, ui.msg[1], C_HI);
    } else {
        int32_t x = cv_text(8, 6, &FONT_B, APP_NAME, C_WHITE);
        t[0] = 0;
        text_cat(t, "CPU ");
        int_text((int32_t)plat_cpu_pct(), nm, 0);
        text_cat(t, nm);
        text_cat(t, "%");
        cv_text(x + 12, 9, &FONT_XS, t, C_DIM);
        cv_text(232 - text_w(&FONT_XS, set.playing ? "PLAYING" : "STOPPED"), 9, &FONT_XS,
                set.playing ? "PLAYING" : "STOPPED", set.playing ? C_HI : C_DIM);
    }
    cv_blit(0, 0);

    /* the three lamps, the layer being edited marked; the root; that layer's pattern */
    cv_begin(240, 152, C_BLACK);
    for (l = 0; l < N_EDIT; l++) {
        int32_t cx = 30 + l * 60;
        float light, level;
        if (l == PAD_EDIT) {
            light = fm_maxf(gt_pad_light[0], fm_maxf(gt_pad_light[1], gt_pad_light[2]));
            level = (float)set.pad.level * 0.01f;
        } else {
            light = gt_vactrol[l];
            level = (float)set.ly[l].level * 0.01f;
        }
        draw_lamp(cx, 30, light, level);
        cv_text(cx - text_w(&FONT_B, LAYER_NAME[l]) / 2, 62, &FONT_B, LAYER_NAME[l], l == ui.layer ? C_HI : C_DIM);
        if (l == ui.layer)
            cv_rect(cx - 10, 86, 20, 2, C_HI);
    }
    t[0] = 0;
    text_cat(t, "ROOT ");
    note_text(set.root, nm);
    text_cat(t, nm);
    text_cat(t, set.minor ? " MINOR" : " MAJOR");
    cv_text(8, 98, &FONT_XS, t, C_GRAY);
    t[0] = 0;
    text_cat(t, "TEMPO ");
    tempo_text(nm);
    text_cat(t, nm);
    cv_text(232 - text_w(&FONT_XS, t), 98, &FONT_XS, t, C_GRAY);
    if (ui.layer == PAD_EDIT)
        draw_pad(110, 38);
    else
        draw_pattern(ui.layer, 110, 38);
    cv_blit(0, 32);

    /* the knobs */
    cv_begin(240, 52, C_BLACK);
    cv_rect(0, 0, 240, 1, C_LINE);
    for (i = 0; i < 4; i++) {
        int32_t x = 4 + i * 55, k = ui.page * 4 + i;
        if (!knob_name(k)[0])
            continue;
        knob_text(k, t);
        cv_text(x, 8, &FONT_XS, knob_name(k), C_GRAY);
        cv_text(x, 24, &FONT_B, t, C_HI);
    }
    for (i = 0; i < NPAGES; i++)
        cv_rect(228, 10 + i * 12, 6, 6, i == ui.page ? C_GRAY : C_LINE);
    cv_blit(0, 188);
}

void app_ui_init(void)
{
    palette_ciani();
    lcd_fill(0, 0, 240, 240, C_BLACK);
    ui.redraw = 1;
}

void app_frame(void)
{
    static uint32_t last_draw;
    uint32_t now = plat_ms();
    input();
    speak();
    if (ui.msg_until && now >= ui.msg_until) {
        ui.msg_until = 0;
        ui.redraw = 1;
    }
    if (now - last_draw >= 40u)          /* the lamps and the pattern follow the sound */
        ui.redraw = 1;
    if (ui.redraw) {
        ui.redraw = 0;
        last_draw = now;
        draw();
    }
}

#ifdef PLAT_HOST
int app_expect(const char *what, int *got)
{
    const layer_set_t *y = &set.ly[ui.layer < GT_LAYERS ? ui.layer : 0];
    if (!strcmp(what, "pad_level"))
        *got = set.pad.level;
    else if (!strcmp(what, "voicing"))
        *got = set.pad.voicing;
    else if (!strcmp(what, "swell"))
        *got = set.pad.swell;
    else if (!strcmp(what, "pad_light"))   /* thousandths, the brightest note */
        *got = (int)(fm_maxf(gt_pad_light[0], fm_maxf(gt_pad_light[1], gt_pad_light[2])) * 1000.0f);
    else if (!strcmp(what, "playing"))
        *got = set.playing;
    else if (!strcmp(what, "root"))
        *got = set.root;
    else if (!strcmp(what, "layer"))
        *got = ui.layer;
    else if (!strcmp(what, "pitch"))
        *got = y->pitch;
    else if (!strcmp(what, "speed"))
        *got = SPEED_TICKS[y->speed];
    else if (!strcmp(what, "minor"))
        *got = set.minor;
    else if (!strcmp(what, "tempo"))
        *got = set.tempo;
    else if (!strcmp(what, "strike"))
        *got = y->strike;
    else if (!strcmp(what, "decay"))
        *got = y->decay;
    else if (!strcmp(what, "ratio"))
        *got = RATIOS[y->ratio];
    else if (!strcmp(what, "index"))
        *got = y->index;
    else if (!strcmp(what, "fold"))
        *got = y->fold;
    else if (!strcmp(what, "res"))
        *got = y->res;
    else if (!strcmp(what, "length"))
        *got = y->length;
    else if (!strcmp(what, "uncert"))
        *got = y->uncert;
    else if (!strcmp(what, "bloom"))
        *got = y->bloom;
    else if (!strcmp(what, "level"))
        *got = y->level;
    else if (!strcmp(what, "dirty"))
        *got = set_dirty;
    else if (!strcmp(what, "strikes"))
        *got = (int)gt_strikes;
    else if (!strcmp(what, "mutations"))
        *got = (int)gt_mutations;
    else
        return 0;
    return 1;
}
#endif
