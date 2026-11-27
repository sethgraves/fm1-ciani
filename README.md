# CIANI (working name)

Firmware for the M-VAVE FM-1, in progress: a Buchla-style generative voice, after Suzanne Ciani's 1970s solo
Buchla concerts. Plucked, bubbling notes through a low pass gate, patterns that shift while they play, sound moving
across the stereo field.

![CIANI on the FM-1](app/docs/img/screen-playing.png)

## Where it is

Step 2 of 6: an FM pair (two sines, one bending the other, after the Buchla 259's complex oscillator) through a
model of the Buchla 292 low pass gate, struck on a steady pulse. The screen shows the vactrol's light as a lamp.

| Step | | |
| --- | --- | --- |
| 1 | One note: a sine through the low pass gate | done |
| 2 | The complex oscillator (an FM pair) into the gate | **now** |
| 3 | The wavefolder between them | |
| 4 | v2: sequencer, Source of Uncertainty, playable keys | |
| 5 | v3: movement across the stereo field | |
| 6 | Macros, presets, release | |

## The controls (step 2)

| Control | |
| --- | --- |
| PLAY | the pulse on / off (the last strike rings out) |
| K1 to K4 | PITCH (from A3), RATE (strikes a second), STRIKE (how hard), DECAY (the vactrol's fall) |
| SELECT | the second page: RATIO (the modulator's pitch over the carrier's), INDEX (how hard it pushes), RES (the gate's lowpass resonance, 0 is combo mode) |
| SAVE | keeps it for the next power-on |

## The gate

Written from Julian Parker and Stefano D'Angelo, [A Digital Model of the Buchla
Lowpass-Gate](https://dafx.de/paper-archive/details/uqLQLFI9j52bBmv10UKKMg) (DAFx 2013): the 292's audio circuit
(their equations 5 and 6, with C3's term folded in so it is one 2 x 2 linear system, integrated with the trapezoidal
rule), the vactrol's current-to-resistance curve (their equation 39), and the vactrol's slow fall, quicker while it
is bright. The strike is a short pulse of LED current, as a pinged 292. See `app/dsp/gate.c`.

## Building

Built from DREAM (sethgraves/fm1-dream), itself from AMB-1 (charlesvestal/fm1-amb), on fm1-base. The firmware
builds on GitHub (Actions, "CIANI firmware"); the simulator builds anywhere:

```
python3 base/tools/build.py app --host
app/build/host/ciani_host app/tests/basic.txt OUTDIR     # audio and screenshots into OUTDIR
```

MPL-2.0; see [LICENSING.md](LICENSING.md).

M-VAVE and FM-1 are trademarks of their owners. This firmware is not affiliated with M-VAVE, Buchla, or Suzanne Ciani.
