# CIANI manual (working name, v2)

Three layers and a pad. The layers are as the several sequences a Buchla cabinet ran at once. Each layer is four Buchla-style voices struck by
its own short pattern. All three run on one shared tempo, each at a simple fraction of it, so they land on one grid;
their lengths differ, so together they keep shifting.
Each voice is an FM pair (two sine waves, one bending the
other's pitch), then a model of the Buchla 259's wavefolder, then a model of the Buchla 292 low pass gate. Each
strike lights the gate's vactrol; it opens loudness and brightness together, then lets them fall back with a soft,
uneven decay. Each layer has a role built in:
- **A, the arpeggio**: up and down through the chord (root, third, fifth, octave), round, in the middle.
- **B, the bass**: root, fifth and octave, dark and warm, its notes held a little.
- **C, the lead**, after a space Moog: two sawtooth oscillators a hair apart into a four-pole ladder filter that opens
  on each note and settles. Held notes, sliding from note to note (a small step quickly, a leap in a longer swoop;
  UNCERT now and then stretches one into a long sweep), a slow vibrato coming in on held notes, in a stereo reverb
  so it stands apart. On the lead, RATIO tunes the second saw (1.00 unison, 1.50 a fifth, 2.00 an octave), INDEX
  sets how far the filter opens on each note, FOLD is the drive into the filter, and RES its resonance.

The timbre moves on its own: each layer has three slow LFOs, at unrelated speeds, sweeping its fold and FM depth
inside the notes, so the layers swell, bite and soften at different times. FOLD and INDEX set where they sweep from.

Under them, the pad holds an open chord on the root: three notes of the same voice, the gates held open and breathing
slowly, each out of step with the others, so it swells and settles but never drops out. It follows the keys, gliding to
the new chord.

The lamps on the screen are each layer's and the pad's vactrol light; the bars under them are the edited layer's pattern.

The keys steer rather than play: press one and every layer moves to that key together.

- **PLAY**: the layers on or off. The last notes ring out.
- **ALGO**: what to edit: layer A, B or C, or P, the pad. The pages below are that layer's (the pad's are at the end).
- **PRESET**: the tempo, shared by every layer (beats a second).
- **SEQ**: a new pattern for that layer.
- **KEYS**, **OCT -** and **OCT +**: move everything to that key, or an octave down or up.
- **Two keys**: hold a key with the one three above it and everything moves there and turns minor; with the one four
  above it, major. It starts in minor.
- **SELECT**: the page, 1 to 3.

Page 1
- **PITCH**: the layer's pitch from the root, two octaves either way.
- **SPEED**: the layer's steps against the tempo: 1/4, 1/3, 1/2, 2/3, 1, 3/2, 2, 3 or 4 a beat.
- **STRIKE**: how hard each note hits. Harder is louder and lights the vactrol longer. The first of each four steps
  hits full, the third a little less, the others softer, for a groove.
- **DECAY**: how slowly the vactrol goes dark, 60 ms to 2.5 s. Low is short and dry; high is long and blurred.

Page 2
- **RATIO**: the modulator's pitch over the carrier's. Whole and half numbers (1.00, 1.50, 2.00) stay in tune; the
  others (1.41, 2.76, 3.17) clang like bells and metal.
- **INDEX**: how hard the modulator pushes. 0 is a pure sine; higher is brighter, then growling.
- **FOLD**: the wavefolder. 0 is clean; higher folds the wave back on itself, bright and rubbery.
- **RES**: the gate's lowpass resonance. 0 is combo mode, the 292's usual setting.

Page 3
- **LENGTH**: steps in the pattern, 1 to 16.
- **UNCERT**: the Source of Uncertainty. 0 repeats the pattern exactly; higher, notes move, steps drop out and come
  back, and each note's fold, decay and strike wander.
- **BLOOM**: how much a strike brightens its note. Each note starts bright and settles as it fades.
- **LEVEL**: the layer's loudness. 0 turns it off.

The pad (ALGO to P)
- **PITCH**: the pad's pitch from the root (an octave under it to start).
- **SWELL**: seconds a breath takes, 2 to 60.
- **BREATH**: how far each note rises and falls. 0 holds it steady.
- **BRIGHT**: how far the gates open. Higher is louder and brighter.
- **RATIO**, **INDEX**, **FOLD**, **RES**: the voice, as a layer's.
- **VOICING**: the chord: octaves, fifth, open (root, fifth and the third an octave up) or close.
- **UNCERT**: the notes drift slightly apart, and the timbre wanders.
- **LEVEL**: the pad's loudness. 0 turns it off.

**SAVE** keeps the settings and all three patterns for the next power-on.
