# CIANI (working name)

Firmware for the M-VAVE FM-1, in progress: a Buchla-style generative voice, after Suzanne Ciani's 1970s solo
Buchla concerts. Plucked, bubbling notes through a low pass gate, patterns that shift while they play, sound moving
across the stereo field.

![CIANI on the FM-1](app/docs/img/screen-playing.png)

## Where it is

v2: three layers and a pad. The layers are as the several sequences a Buchla cabinet ran at once. Each layer is four Buchla-style voices (an
FM pair after the 259's complex oscillator, the 259's wavefolder, then a model of the 292 low pass gate) struck by
its own pattern, which a Source of Uncertainty keeps changing. Every layer runs on one shared tempo, at a simple
fraction of it (x1, x1/2, x1/4 ..), so they land on one grid; their lengths (8, 5 and 7 steps) never line up, so
together they keep shifting. The keys steer every layer to a new root together;
they don't play notes. Each layer has a role built in, rather than more knobs: A the arpeggio (up and down the chord,
round, mid), B the bass (root, fifth and octave, dark), C the lead, after a space Moog (two saws a hair apart into a
four-pole ladder filter that opens on each note, held, sliding between notes, a vibrato coming in on held notes, in a
stereo reverb so it stands apart; on it RATIO is the second saw's interval, INDEX the filter's opening, FOLD its drive). Each layer's timbre moves: three slow LFOs a layer, at unrelated speeds, sweep the fold and the FM depth inside its
notes, as a Buchla patch would. Under them the pad holds an open chord on the root, the same voice held open, each note breathing
as a drone (root and fifth held, the top note breathing), with its own slow LFOs and a little of the lead's reverb. The screen shows a lamp for each
layer and the pad, and the edited layer's pattern (or the pad's three notes).

| Step | | |
| --- | --- | --- |
| 1 | One note: a sine through the low pass gate | done |
| 2 | The complex oscillator (an FM pair) into the gate | done |
| 3 | The wavefolder between them | done |
| 4 | v2: sequencer, Source of Uncertainty, steering from the keys, three layers, the pad | **now** |
| 5 | v3: movement across the stereo field | |
| 6 | Macros, presets, release | |

## The controls (v2)

| Control | |
| --- | --- |
| PLAY | the layers on / off (the last notes ring out) |
| ALGO | what to edit: layer A, B or C, or P, the pad |
| PRESET | the tempo, shared by every layer |
| SEQ | a new pattern for that layer |
| KEYS, OCT - / + | move everything to that key, or an octave |
| Two keys | a key with the one three above it: there, and minor; with the one four above: there, and major (minor is the default) |
| SELECT | the page, 1 to 3, for the layer being edited |
| Page 1 | PITCH (the layer's pitch from the root), SPEED (the layer's steps against the tempo, 1/4 to 4), STRIKE (how hard), DECAY (the vactrol's fall) |
| Page 2 | RATIO (the modulator's pitch over the carrier's), INDEX (how hard it pushes), FOLD (the wavefolder), RES (the gate's lowpass resonance, 0 is combo mode) |
| Page 3 | LENGTH (steps), UNCERT (the Source of Uncertainty), BLOOM (how much a strike brightens its note), LEVEL (0 is off) |
| The pad's pages | 1: PITCH, SWELL (seconds a breath), BREATH (how far each note rises and falls), BRIGHT (how open the gates are); 2: RATIO, INDEX, FOLD, RES; 3: VOICING (octaves, fifth, open, close), UNCERT (the notes drift apart, the timbre wanders), LEVEL |
| SAVE | keeps it all, the patterns too |

## The Source of Uncertainty

One amount a layer drives three kinds of chance, after Buchla's random modules: a played step may move its note for
good, so the pattern slowly mutates; two slow random walks lean on each note's fold and decay; and a step may not play
this time round, while each strike lands a little harder or softer. At 0 the pattern repeats exactly.

## The gate

Written from Julian Parker and Stefano D'Angelo, [A Digital Model of the Buchla
Lowpass-Gate](https://dafx.de/paper-archive/details/uqLQLFI9j52bBmv10UKKMg) (DAFx 2013): the 292's audio circuit
(their equations 5 and 6, with C3's term folded in so it is one 2 x 2 linear system, integrated with the trapezoidal
rule), the vactrol's current-to-resistance curve (their equation 39), and the vactrol's slow fall, quicker while it
is bright. The strike is a short pulse of LED current, as a pinged 292. See `app/dsp/gate.c`.

## The wavefolder

The 259's five folding cells and direct path, from Fabián Esqueda, Henri Pöntynen, Vesa Välimäki and Julian
Parker, [Virtual Analog Buchla 259 Wavefolder](https://dafx.de/paper-archive/details/zmNQ8s5sZVhM_ObMB_D8tg)
(DAFx 2017, equations 13 to 18). The paper's antialiasing assumes a pure sine in; here the folder takes an FM pair,
so it is antialiased by the first-order antiderivative method instead.

## Building

Built from DREAM (sethgraves/fm1-dream), itself from AMB-1 (charlesvestal/fm1-amb), on fm1-base. The firmware
builds on GitHub (Actions, "CIANI firmware"); the simulator builds anywhere:

```
python3 base/tools/build.py app --host
app/build/host/ciani_host app/tests/basic.txt OUTDIR     # audio and screenshots into OUTDIR
```

MPL-2.0; see [LICENSING.md](LICENSING.md).

M-VAVE and FM-1 are trademarks of their owners. This firmware is not affiliated with M-VAVE, Buchla, or Suzanne Ciani.
