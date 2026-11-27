/* SPDX-License-Identifier: MPL-2.0
 * Copyright (C) 2026 Seth Graves; built on fm1-base by Charles Vestal */
/* CIANI (working name), v2: a Buchla-style voice (dsp/gate.c: an FM pair, a 259 wavefolder, a 292 low pass gate)
 * struck by a short pattern that the Source of Uncertainty keeps changing. The keys steer the pattern, as one
 * steered a Buchla sequence: they move it to a new root, they do not play notes.
 *
 *   PLAY        the pattern on / off (the last notes ring out)
 *   SEQ         a new pattern
 *   KEYS        move the pattern to that key          OCT - / +   move it an octave
 *   SELECT      the page, 1 to 3:
 *     1  K1 ROOT    the pattern's root note             K2 RATE     steps a second
 *        K3 STRIKE  how hard each note hits the gate    K4 DECAY    the vactrol's fall, short to long
 *     2  K1 RATIO   the modulator's pitch over the carrier's       K2 INDEX  how hard the modulator pushes
 *        K3 FOLD    the wavefolder                      K4 RES      the gate's lowpass resonance (0: combo mode)
 *     3  K1 LENGTH  steps in the pattern                K2 UNCERT   the Source of Uncertainty
 *        K3 BLOOM   how much a strike brightens its note
 *   MASTER      volume                                  SAVE        keeps it all, the pattern too
 *
 * Part of the unity build (device/unity.c, host/plat_host.c), after the platform: gfx.c and announce.c are in scope. */
#include "fastmath.h"
#include "gate.h"

/* --------------------------------------------------------------- settings --- */
#define SET_MAGIC 0x43494134u            /* "CIA4" */
#define ROOT_LO 33                       /* A1 */
#define ROOT_HI 81                       /* A5 */
typedef struct {
    uint32_t magic;
    uint8_t root;                        /* ROOT: a MIDI note, ROOT_LO .. ROOT_HI */
    uint8_t rate;                        /* RATE: tenths of a step a second, 2 .. 160 */
    uint8_t strike;                      /* STRIKE: 0 .. 100 */
    uint8_t decay;                       /* DECAY: 0 .. 100 */
    uint8_t ratio;                       /* RATIO: a place in RATIOS */
    uint8_t index;                       /* INDEX: 0 .. 100 */
    uint8_t fold;                        /* FOLD: 0 .. 100 */
    uint8_t res;                         /* RES: 0 .. 100 */
    uint8_t length;                      /* LENGTH: 1 .. 16 */
    uint8_t uncert;                      /* UNCERT: 0 .. 100 */
    uint8_t bloom;                       /* BLOOM: 0 .. 100 */
    uint8_t playing;
    uint8_t deg[GT_STEPS];               /* the pattern, as saved */
    uint8_t on[GT_STEPS];
} settings_t;
static settings_t set;
static uint8_t set_dirty;

/* the modulator's pitch over the carrier's: whole and half numbers ring in tune (harmonic), the others clang
 * (inharmonic, bell and metal). In hundredths, for the screen */
static const uint16_t RATIOS[] = {50, 75, 100, 125, 141, 150, 175, 200, 250, 276, 300, 317, 350, 400, 500, 700};
#define N_RATIOS ((int32_t)(sizeof RATIOS / sizeof RATIOS[0]))
#define RATIO_ONE 2

static void settings_defaults(void)
{
    set.magic = SET_MAGIC;
    set.root = 57;                       /* A3 */
    set.rate = 40;
    set.strike = 60;
    set.decay = 40;
    set.ratio = RATIO_ONE;
    set.index = 30;
    set.fold = 30;
    set.res = 0;
    set.length = 8;
    set.uncert = 30;
    set.bloom = 40;
    set.playing = 1;
}

static int settings_ok(void)
{
    int i;
    if (set.magic != SET_MAGIC || set.root < ROOT_LO || set.root > ROOT_HI || set.rate < 2 || set.rate > 160 ||
        set.strike > 100 || set.decay > 100 || set.ratio >= N_RATIOS || set.index > 100 || set.fold > 100 ||
        set.res > 100 || set.length < 1 || set.length > GT_STEPS || set.uncert > 100 || set.bloom > 100 ||
        set.playing > 1)
        return 0;
    for (i = 0; i < GT_STEPS; i++)
        if (set.deg[i] >= GT_DEGREES || set.on[i] > 1)
            return 0;
    return 1;
}

/* -------------------------------------------------------------- the voice --- */
static gt_state_t st;
static uint8_t st_dirty;

static void voice_update(void)
{
    float x = (float)set.index * 0.01f;
    st.root_hz = 440.0f * fm_exp2f(((float)set.root - 69.0f) * (1.0f / 12.0f));
    st.rate = (float)set.rate * 0.1f;
    st.strike = (float)set.strike * 0.01f;
    st.decay = (float)set.decay * 0.01f;
    st.ratio = (float)RATIOS[set.ratio] * 0.01f;
    st.index = 10.0f * x * x;            /* fine at the gentle end, where most of the sweetness is */
    st.fold = (float)set.fold * 0.01f;
    st.res = (float)set.res * 0.01f;
    st.length = set.length;
    st.uncert = (float)set.uncert * 0.01f;
    st.bloom = (float)set.bloom * 0.01f;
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
    gt_init();
    if (plat_store_load(OBJ_SETTINGS, &set, sizeof set) == (int)sizeof set && settings_ok()) {
        gt_pattern_set(set.deg, set.on);
    } else {
        settings_defaults();
        st.seed = plat_ms() ^ 0x2545F491u;   /* the first pattern: a new one on a first power-on */
        st.reseed = 1;
    }
    voice_update();
    voice_push();
}

/* MIDI in steers too: a note-on moves the pattern to that note, as a key does */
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
    b[0] = 0;
    text_cat(b, NOTE[m % 12]);
    int_text(m / 12 - 1, o, 0);
    text_cat(b, o);
}

/* --------------------------------------------------------------------- UI --- */
static struct {
    char msg[2][28];
    uint32_t msg_until;
    uint32_t btn, keys;
    uint8_t redraw;
    uint8_t page;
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
static const char *const KNOB_NAME[NPAGES * 4] = {"ROOT", "RATE",  "STRIKE", "DECAY", "RATIO", "INDEX",
                                                  "FOLD", "RES",   "LENGTH", "UNCERT", "BLOOM", ""};

static void knob_text(int k, char *t)
{
    char u[8];
    t[0] = 0;
    switch (k) {
    case 0:
        note_text(set.root, t);
        break;
    case 1:                              /* "4.0" */
        int_text(set.rate / 10, t, 0);
        text_cat(t, ".");
        int_text(set.rate % 10, u, 0);
        text_cat(t, u);
        break;
    case 2:
        int_text(set.strike, t, 0);
        break;
    case 3:
        int_text(set.decay, t, 0);
        break;
    case 4:                              /* "2.76" */
        int_text(RATIOS[set.ratio] / 100, t, 0);
        text_cat(t, ".");
        int_text(RATIOS[set.ratio] % 100 / 10, u, 0);
        text_cat(t, u);
        int_text(RATIOS[set.ratio] % 10, u, 0);
        text_cat(t, u);
        break;
    case 5:
        int_text(set.index, t, 0);
        break;
    case 6:
        int_text(set.fold, t, 0);
        break;
    case 7:
        int_text(set.res, t, 0);
        break;
    case 8:
        int_text(set.length, t, 0);
        break;
    case 9:
        int_text(set.uncert, t, 0);
        break;
    case 10:
        int_text(set.bloom, t, 0);
        break;
    default:
        break;
    }
}

static void knob_turn(int k, int32_t e)
{
    char t[16];
    switch (k) {
    case 0:
        set.root = (uint8_t)clamp((int32_t)set.root + e, ROOT_LO, ROOT_HI);
        break;
    case 1:
        set.rate = (uint8_t)clamp((int32_t)set.rate + e * (set.rate >= 40 ? 5 : 1), 2, 160);
        break;
    case 2:
        set.strike = (uint8_t)clamp((int32_t)set.strike + e * 2, 0, 100);
        break;
    case 3:
        set.decay = (uint8_t)clamp((int32_t)set.decay + e * 2, 0, 100);
        break;
    case 4:
        set.ratio = (uint8_t)clamp((int32_t)set.ratio + e, 0, N_RATIOS - 1);
        break;
    case 5:
        set.index = (uint8_t)clamp((int32_t)set.index + e * 2, 0, 100);
        break;
    case 6:
        set.fold = (uint8_t)clamp((int32_t)set.fold + e * 2, 0, 100);
        break;
    case 7:
        set.res = (uint8_t)clamp((int32_t)set.res + e * 2, 0, 100);
        break;
    case 8:
        set.length = (uint8_t)clamp((int32_t)set.length + e, 1, GT_STEPS);
        break;
    case 9:
        set.uncert = (uint8_t)clamp((int32_t)set.uncert + e * 2, 0, 100);
        break;
    case 10:
        set.bloom = (uint8_t)clamp((int32_t)set.bloom + e * 2, 0, 100);
        break;
    default:
        return;
    }
    set_dirty = 1;
    voice_update();
    knob_text(k, t);
    app_say(KNOB_NAME[k], t);
}

static void steer(int32_t note)          /* the pattern to a new root */
{
    char t[8];
    note = clamp(note, ROOT_LO, ROOT_HI);
    if (note == set.root)
        return;
    set.root = (uint8_t)note;
    set_dirty = 1;
    voice_update();
    note_text(set.root, t);
    app_say("ROOT", t);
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
        } else if (k == B_SEQ) {
            st.reseed++;
            st.seed = plat_ms() * 2654435761u ^ gt_strikes;
            set_dirty = 1;
            st_dirty = 1;
            app_say("NEW PATTERN", "");
        } else if (k == B_OCTDN) {
            steer((int32_t)set.root - 12);
        } else if (k == B_OCTUP) {
            steer((int32_t)set.root + 12);
        } else if (k == B_SAVE) {
            int i;
            for (i = 0; i < GT_STEPS; i++) {
                set.deg[i] = gt_deg[i];
                set.on[i] = gt_on[i];
            }
            if (plat_store_save(OBJ_SETTINGS, &set, sizeof set) == 0) {
                set_dirty = 0;
                app_say("SAVED", "");
            } else {
                app_say("SAVE", "FAILED");
            }
        }
    }
    for (k = 0; k < NKEYS; k++)          /* a key pressed steers: F3 is key 0 */
        if ((keys & (1u << k)) && !(ui.keys & (1u << k)))
            steer(53 + (int32_t)k);
    ui.keys = keys;
    if (midi_root_new) {
        midi_root_new = 0;
        steer(midi_root);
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
/* warm on black: the vactrol's lamp. The platform's five steps (gfx.c), the hue in the two brightest */
static const uint16_t CPAL[5] = {RGB(52, 40, 30), RGB(110, 90, 70), RGB(196, 178, 156), RGB(255, 170, 80),
                                 RGB(255, 120, 40)};
static void palette_ciani(void)
{
    int k;
    for (k = 0; k < 5; k++)
        pal[k] = CPAL[k];
}

/* the lamp: a disc whose light is the brightest voice's vactrol, a soft halo around it */
static void draw_lamp(int32_t cx, int32_t cy, float v)
{
    int32_t x, y;
    const int32_t R = 44, r = 17;
    float k = fm_sqrtf(fm_clampf(v, 0.0f, 1.0f));   /* the eye: a dim lamp still shows */
    for (y = -R; y <= R; y++) {
        for (x = -R; x <= R; x++) {
            float d2 = (float)(x * x + y * y), f;
            if (d2 > (float)(R * R))
                continue;
            if (d2 <= (float)(r * r))
                f = 0.12f + 0.88f * k;   /* the lamp itself, never quite black: you can see it is there */
            else
                f = k * 0.55f / (1.0f + (d2 - (float)(r * r)) * (1.0f / 220.0f));
            if (f > 0.02f)
                cv_pset(cx + x, cy + y, RGB((uint32_t)fm_minf(255.0f * f, 255.0f), (uint32_t)fm_minf(150.0f * f, 255.0f),
                                            (uint32_t)fm_minf(60.0f * f, 255.0f)));
        }
    }
}

/* the pattern: a column a step, its note as height; a rest a dot; the step struck last lit */
static void draw_pattern(int32_t y0, int32_t h)
{
    int32_t i;
    const int32_t w = 14, x0 = (240 - GT_STEPS * w) / 2;
    for (i = 0; i < GT_STEPS; i++) {
        int32_t x = x0 + i * w;
        uint16_t c;
        if (i >= set.length) {
            cv_rect(x + 5, y0 + h - 2, 3, 2, C_LINE);
            continue;
        }
        c = i == gt_pos ? (gt_skipped ? C_DIM : C_HI) : C_GRAY;
        if (gt_on[i]) {
            int32_t bh = 4 + (int32_t)gt_deg[i] * (h - 4) / (GT_DEGREES - 1);
            cv_rect(x + 3, y0 + h - bh, 8, bh, c);
        } else {
            cv_rect(x + 5, y0 + h - 4, 4, 4, i == gt_pos ? C_DIM : C_LINE);
        }
    }
}

void app_splash(void)
{
    palette_ciani();
    lcd_fill(0, 0, 240, 240, C_BLACK);
}

static void draw(void)
{
    char t[32], nm[12];
    int32_t i;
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

    /* the lamp, the root beside it, the pattern under both */
    cv_begin(240, 152, C_BLACK);
    draw_lamp(70, 52, gt_vactrol);
    note_text(set.root, t);
    cv_text(140, 22, &FONT_L, t, C_HI);
    cv_text(140, 60, &FONT_XS, "ROOT", C_GRAY);
    t[0] = 0;
    text_cat(t, "UNCERT ");
    int_text(set.uncert, nm, 0);
    text_cat(t, nm);
    cv_text(140, 76, &FONT_XS, t, set.uncert ? C_DIM : C_LINE);
    draw_pattern(108, 40);
    cv_blit(0, 32);

    /* the knobs */
    cv_begin(240, 52, C_BLACK);
    cv_rect(0, 0, 240, 1, C_LINE);
    for (i = 0; i < 4; i++) {
        int32_t x = 4 + i * 55, k = ui.page * 4 + i;
        if (!KNOB_NAME[k][0])
            continue;
        knob_text(k, t);
        cv_text(x, 8, &FONT_XS, KNOB_NAME[k], C_GRAY);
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
    if (now - last_draw >= 40u)          /* the lamp and the pattern follow the sound */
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
    if (!strcmp(what, "playing"))
        *got = set.playing;
    else if (!strcmp(what, "root"))
        *got = set.root;
    else if (!strcmp(what, "rate"))
        *got = set.rate;
    else if (!strcmp(what, "strike"))
        *got = set.strike;
    else if (!strcmp(what, "decay"))
        *got = set.decay;
    else if (!strcmp(what, "ratio"))
        *got = RATIOS[set.ratio];
    else if (!strcmp(what, "index"))
        *got = set.index;
    else if (!strcmp(what, "fold"))
        *got = set.fold;
    else if (!strcmp(what, "res"))
        *got = set.res;
    else if (!strcmp(what, "length"))
        *got = set.length;
    else if (!strcmp(what, "uncert"))
        *got = set.uncert;
    else if (!strcmp(what, "bloom"))
        *got = set.bloom;
    else if (!strcmp(what, "dirty"))
        *got = set_dirty;
    else if (!strcmp(what, "strikes"))
        *got = (int)gt_strikes;
    else if (!strcmp(what, "mutations"))
        *got = (int)gt_mutations;
    else if (!strcmp(what, "deg0"))
        *got = gt_deg[0];
    else if (!strcmp(what, "vactrol"))   /* thousandths */
        *got = (int)(gt_vactrol * 1000.0f + 0.5f);
    else
        return 0;
    return 1;
}
#endif
