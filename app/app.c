/* SPDX-License-Identifier: MPL-2.0
 * Copyright (C) 2026 Seth Graves; built on fm1-base by Charles Vestal */
/* CIANI (working name), step 3: an FM pair (the complex oscillator), a Buchla 259 wavefolder, a Buchla low pass gate model
 * (dsp/gate.c), struck on a pulse.
 * The screen shows the vactrol's light as a lamp.
 *
 *   PLAY        the pulse on / off (the last strike rings out)
 *   K1 PITCH    semitones from A3 (220 Hz)                 K2 RATE     strikes a second
 *   K3 STRIKE   how hard each strike hits the gate         K4 DECAY    the vactrol's fall, short to long
 *   SELECT      the second page:  K1 RATIO  the modulator's pitch over the carrier's
 *                                 K2 INDEX  how hard the modulator pushes (0: a pure sine)
 *                                 K3 FOLD   the wavefolder: clean to bright and rubbery
 *                                 K4 RES    the gate's lowpass resonance (0: combo mode)
 *   MASTER      volume                                      SAVE        keeps it for the next power-on
 *
 * Part of the unity build (device/unity.c, host/plat_host.c), after the platform: gfx.c and announce.c are in scope. */
#include "fastmath.h"
#include "gate.h"

/* --------------------------------------------------------------- settings --- */
#define SET_MAGIC 0x43494133u            /* "CIA3" */
typedef struct {
    uint32_t magic;
    int8_t semi;                         /* PITCH: -24 .. +24 from A3 */
    uint8_t rate;                        /* RATE: tenths of a strike a second, 2 .. 120 */
    uint8_t strike;                      /* STRIKE: 0 .. 100 */
    uint8_t decay;                       /* DECAY: 0 .. 100 */
    uint8_t res;                         /* RES: 0 .. 100 */
    uint8_t ratio;                       /* RATIO: a place in RATIOS */
    uint8_t index;                       /* INDEX: 0 .. 100 */
    uint8_t fold;                        /* FOLD: 0 .. 100 */
    uint8_t playing;
} settings_t;
static settings_t set;

/* the modulator's pitch over the carrier's: whole and half numbers ring in tune (harmonic), the others clang
 * (inharmonic, bell and metal). In hundredths, for the screen */
static const uint16_t RATIOS[] = {50, 75, 100, 125, 141, 150, 175, 200, 250, 276, 300, 317, 350, 400, 500, 700};
#define N_RATIOS ((int32_t)(sizeof RATIOS / sizeof RATIOS[0]))
#define RATIO_ONE 2
static uint8_t set_dirty;

static void settings_defaults(void)
{
    set.magic = SET_MAGIC;
    set.semi = 0;
    set.rate = 20;
    set.strike = 60;
    set.decay = 50;
    set.res = 0;
    set.ratio = RATIO_ONE;
    set.index = 30;
    set.fold = 30;
    set.playing = 1;
}

static int settings_ok(void)
{
    return set.magic == SET_MAGIC && set.semi >= -24 && set.semi <= 24 && set.rate >= 2 && set.rate <= 120 &&
           set.strike <= 100 && set.decay <= 100 && set.res <= 100 && set.ratio < N_RATIOS &&
           set.index <= 100 && set.fold <= 100 && set.playing <= 1;
}

/* -------------------------------------------------------------- the voice --- */
static gt_state_t st;
static uint8_t st_dirty;

static float pitch_hz(void) { return 220.0f * fm_exp2f((float)set.semi * (1.0f / 12.0f)); }

static void voice_update(void)
{
    st.hz = pitch_hz();
    st.rate = (float)set.rate * 0.1f;
    st.strike = (float)set.strike * 0.01f;
    st.decay = (float)set.decay * 0.01f;
    st.res = (float)set.res * 0.01f;
    st.ratio = (float)RATIOS[set.ratio] * 0.01f;
    {
        float x = (float)set.index * 0.01f;
        st.index = 10.0f * x * x;        /* fine at the gentle end, where most of the sweetness is */
    }
    st.fold = (float)set.fold * 0.01f;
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
    if (plat_store_load(OBJ_SETTINGS, &set, sizeof set) != (int)sizeof set || !settings_ok())
        settings_defaults();
    voice_update();
    voice_push();
}

void app_render(int32_t *lr, uint32_t n, uint32_t master_q12)
{
    uint32_t pkt;
    int port;
    while (plat_midi_in(&pkt, &port))    /* nothing plays from MIDI yet (keys come in v2): the queue drained */
        ;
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
static void note_text(char *b)           /* "A3", "C#4" */
{
    int32_t m = 57 + set.semi;           /* A3 = MIDI 57 */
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
    uint32_t btn;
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

/* two pages of four */
static const char *const KNOB_NAME[8] = {"PITCH", "RATE", "STRIKE", "DECAY", "RATIO", "INDEX", "FOLD", "RES"};

static void knob_text(int k, char *t)
{
    char u[8];
    t[0] = 0;
    switch (k) {
    case 0:
        note_text(t);
        break;
    case 1:                              /* "2.0" */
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
    default:
        break;
    }
}

static void knob_turn(int k, int32_t e)
{
    char t[16];
    switch (k) {
    case 0:
        set.semi = (int8_t)clamp(set.semi + e, -24, 24);
        break;
    case 1:
        set.rate = (uint8_t)clamp((int32_t)set.rate + e * (set.rate >= 40 ? 5 : 1), 2, 120);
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
    default:
        return;
    }
    set_dirty = 1;
    voice_update();
    knob_text(k, t);
    app_say(KNOB_NAME[k], t);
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
    uint32_t btn = plat_buttons(), k;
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
        } else if (k == B_SAVE) {
            if (plat_store_save(OBJ_SETTINGS, &set, sizeof set) == 0) {
                set_dirty = 0;
                app_say("SAVED", "");
            } else {
                app_say("SAVE", "FAILED");
            }
        }
    }
    if ((e = plat_enc(EN_SELECT)) != 0) {
        ui.page = (uint8_t)(e > 0);
        app_say(ui.page ? "PAGE 2" : "PAGE 1", "");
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
    plat_leds((set.playing ? 1u << B_PLAY : 0u) | (set_dirty ? 1u << B_SAVE : 0u), 0);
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

/* the lamp: a disc whose light is the vactrol's, a soft halo around it. Centre (cx, cy) in the canvas */
static void draw_lamp(int32_t cx, int32_t cy, float v)
{
    int32_t x, y;
    float k = fm_clampf(v, 0.0f, 1.0f);
    k = fm_sqrtf(k);                     /* the eye: a dim lamp still shows */
    for (y = -56; y <= 56; y++) {
        for (x = -56; x <= 56; x++) {
            float d2 = (float)(x * x + y * y), f;
            if (d2 > 56.0f * 56.0f)
                continue;
            if (d2 <= 22.0f * 22.0f)
                f = 0.12f + 0.88f * k;   /* the lamp itself, never quite black: you can see it is there */
            else
                f = k * 0.55f / (1.0f + (d2 - 484.0f) * (1.0f / 300.0f));
            if (f > 0.02f)
                cv_pset(cx + x, cy + y, RGB((uint32_t)fm_minf(255.0f * f, 255.0f), (uint32_t)fm_minf(150.0f * f, 255.0f),
                                            (uint32_t)fm_minf(60.0f * f, 255.0f)));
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

    /* the lamp, and the note beside it */
    cv_begin(240, 150, C_BLACK);
    draw_lamp(84, 75, gt_vactrol);
    note_text(t);
    cv_text(160, 50, &FONT_L, t, C_HI);
    cv_text(160, 88, &FONT_XS, "FM PAIR", C_GRAY);
    knob_text(4, nm);
    cv_text(160 + text_w(&FONT_XS, "FM PAIR ") , 88, &FONT_XS, nm, C_DIM);
    cv_text(160, 104, &FONT_XS, set.res ? "LOWPASS MODE" : "COMBO MODE", C_DIM);
    cv_blit(0, 34);

    /* the knobs */
    cv_begin(240, 50, C_BLACK);
    cv_rect(0, 0, 240, 1, C_LINE);
    for (i = 0; i < 4; i++) {
        int32_t x = 4 + i * 57, k = ui.page * 4 + i;
        if (!KNOB_NAME[k][0])
            continue;
        knob_text(k, t);
        cv_text(x, 8, &FONT_XS, KNOB_NAME[k], C_GRAY);
        cv_text(x, 24, &FONT_B, t, C_HI);
    }
    cv_rect(226, 12, 6, 6, ui.page ? C_LINE : C_GRAY);
    cv_rect(226, 26, 6, 6, ui.page ? C_GRAY : C_LINE);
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
    if (now - last_draw >= 40u)          /* the lamp follows the vactrol */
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
    else if (!strcmp(what, "semi"))
        *got = set.semi;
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
    else if (!strcmp(what, "dirty"))
        *got = set_dirty;
    else if (!strcmp(what, "strikes"))
        *got = (int)gt_strikes;
    else if (!strcmp(what, "vactrol"))   /* thousandths */
        *got = (int)(gt_vactrol * 1000.0f + 0.5f);
    else
        return 0;
    return 1;
}
#endif
