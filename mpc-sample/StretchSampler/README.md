# Stretch Sampler for the Akai MPC Sample

The Mac plug-in's timestretch as an instrument for [MPC SXL](https://mpcsxl.com): put WAVs on the card, play them from the pads, stretch the whole sample. (Akai's stock firmware takes effect plugins only; the [Knob FX version](../TimestretchFX/README.md) runs there.)

**Status: test release. Passes Akai's simulator and our own tests; not yet confirmed on a real MPC Sample.**

Install steps: [INSTALL.txt](INSTALL.txt) (also in the zip). WAVs go in the plugin's `data/Samples` folder on the card: up to 64 files, about 6 minutes in all. A test break is included.

## Pages

| Page | K1 | K2 | K3 |
|---|---|---|---|
| 1 STRETCH | Stretch 25-2000 % | Cycle 20-2000 | Pitch ±24 |
| 2 SAMPLE | Sample | Start | End |
| 3 PLAY | Play: ONE SHOT, GATE, LOOP | Voices: MONO, POLY (4) | Fit: OFF, 1 beat to 8 bars |
| 4 KEYS | Key Track Off / On | Root | Fine |
| 5 LEVEL | Attack | Velocity | Volume |

- **Fit** sets the stretch so the sample lasts that long at the project's tempo (4 beats to the bar). OFF uses the Stretch knob.
- **Pitch** doesn't change the length, as in the Mac plug-in.
- **Key Track** off: every pad plays the sample at its own pitch. On: pads play it chromatically around Root (60 = C3).
- Stretch, Cycle and Pitch can be turned while a note sounds. Sample, Start, End and the PLAY page apply from the next note.
- A project remembers its sample by file name, so adding files doesn't change old projects.

## Same sound as the Mac plug-in

The test compares its output with `Akaizer.cpp` sample for sample, at 50 to 500 % and several pitches: identical. (Files that aren't 44.1 kHz are converted to it when they load.)

## Test checklist (on the MPC Sample)

Save your project first.

- [ ] **Loads** in SXL's instrument selector; the test break plays.
- [ ] **Your WAVs**: add some to `data/Samples`, restart SXL: they are on the SAMPLE page.
- [ ] **Screen**: three big controls a page, and K1, K2, K3 move those three.
- [ ] **Fit**: a 2-bar break, Fit 2 BARS: loops in time at a new tempo.
- [ ] **Stretch** 50 %, 200 %, 800 %, and turned while playing. Cycle down for the metallic ring.
- [ ] **CPU**: POLY, Key Track on, 4 notes held with a pattern playing. (MONO is much lighter.)
- [ ] **Save and reload** the project: same sample, same settings.

## CPU

About 0.4 % of real time for one note and 2.2 % for four pitched notes on a Cortex-A78. The MPC Sample's processor is much slower; only the hardware test gives the real figure.
