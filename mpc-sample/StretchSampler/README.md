# Stretch Sampler for the Akai MPC Sample

Choppage's Akai stretch as an instrument for [MPC SXL](https://mpcsxl.com): pick any WAV on the card, play it from the pads, stretch the whole sample. (Akai's stock firmware takes effect plugins only; the [Knob FX version](../TimestretchFX/README.md) runs there.)

**Status: test release. Passes Akai's simulator and our own tests; not yet confirmed on a real MPC Sample.**

Install steps: [INSTALL.txt](INSTALL.txt) (also in the zip). A test break is included.

## Pages

| Page | K1 | K2 | K3 |
|---|---|---|---|
| 1 STRETCH | Stretch 25-2000 % | Cycle 20-2000 | Pitch ±24 |
| 2 SAMPLE | Place | Folder | Sample |
| 3 TRIM | Start | End | Reverse |
| 4 PLAY | Play: ONE SHOT, GATE, LOOP | Voices: MONO, POLY (4) | Fit: OFF, 1 beat to 8 bars |
| 5 KEYS | Key Track Off / On | Root | Fine |
| 6 LEVEL | Attack | Velocity | Volume |
| 7 FILTER | Filter: LP 24, LP 12, BAND, HIGH | Cutoff | Reso |
| 8 LFO 1 | Shape | Rate | Run: FREE, TRIG, ONE SHOT, SYNC, SYNC TRG, SYNC ONE |
| 9 LFO 1 AMT | LFO Amt | Env Amt | Decay |
| 10 LFO 2 | Shape 2 | Rate 2 | Run 2 |
| 11 LFO 2 AMT | Str Amt | Cyc Amt | Pit Amt |
| 12 MY PRESETS | Slot 1-32 | Action: LOAD, -, SAVE | Name |
| 13 RESAMPLE | Length: NOTE, 1, 2, 4, 8 BARS | Record: -, REC | Then: STAY, LOAD IT |

- **Place** is a top-level folder on the card, CARD (loose WAVs at the top), or MY WAVS (the plugin's own `data/Samples`). **Folder** steps through every folder inside it that has WAVs; one with more than 32 is split into banks ("Kicks 1", "Kicks 2"). **Sample** loads as you stop turning.
- A new WAV saved into the open folder appears within a few seconds, without a restart. It has to be a WAV file on the card: a resample that is only in an unsaved project isn't one yet.
- WAVs up to 40 MB (nearly 4 minutes of 16-bit stereo), 8 to 32 bit, any sample rate. CAN'T READ, TOO BIG and MISSING say what's wrong.
- **Fit** sets the stretch so the sample lasts that long at the project's tempo (4 beats to the bar). OFF uses the Stretch knob.
- **Pitch** doesn't change the length.
- **Key Track** off: every pad plays the sample at its own pitch. On: pads play it chromatically around Root (60 = C3).
- Stretch, Cycle and Pitch can be turned while a note sounds. Sample, the TRIM page and the PLAY page apply from the next note.
- LFO 1 moves the filter: **LFO Amt** says how much. **LFO Amt** and **Env Amt** close the filter from wherever Cutoff is, so they are heard even with it wide open. With LP, Cutoff up, Reso 0 and both at 0 %, the filter is skipped.
- LFO **Run**: SYNC follows the song in beats, TRIG restarts with each note, ONE SHOT plays once per note; SYNC TRG and SYNC ONE are the same in beats. Rate reads in beats or Hz to match.
- **LFO 2 AMT** sends LFO 2 to Stretch (up to 4x and a quarter), Cycle (up to 8x and an eighth) and Pitch (an octave). It moves them around where their knobs are; minus turns it upside down. A moving Stretch changes how long the sample lasts, so with Fit on it won't land exactly on the bar.
- **RESAMPLE** records what this plugin plays. Turn Record to REC and leave it until it says ARMED; recording starts with your next note and runs for Length (NOTE: until the sound has died away, 40 s at most). It then says R01 OK. Turn back to "-" to stop early and keep what there is, and before the next one. The WAV goes in a RESAMPLES folder at the top of the card, with the tempo in its name; pick it there with Place, here or in Choppage Mini. LOAD IT puts it straight into this plugin, with your settings still on it.
- **MY PRESETS** keeps every setting and where the sample is, in 32 slots in the plugin's `data` folder. Pick a Slot, turn Action to LOAD or SAVE and leave it there for a moment until it says LOADED or SAVED; go back to "-" before the next one. Name AUTO uses the sample's name. If the sample has gone, Sample says MISSING and everything else still loads. Keep `data` when you update.
- A project remembers where its sample is on the card, so adding files doesn't change old projects. Don't move or rename a WAV that a project uses.

## Same sound as Choppage

From v0.3.0 it uses Choppage's live Akai grains, like the Knob FX. The test compares it with Choppage's own code at 50 to 500 % and several pitches: within -130 dB. (Files that aren't 44.1 kHz are converted to it when they load.)

## Built on v0.3.0

v0.3.0 is the version confirmed on a real MPC Sample. v0.4.0 and v0.5.0 (57 and 60 controls) went wrong there: knobs did little and the sound was off. Their matrix and full envelope are left out until this step is confirmed. The first six pages, the screens and the engine are v0.3.0's.

## Test checklist (on the MPC Sample)

Save your project first. Use a new track, not one saved with v0.4.0 or v0.5.0.

- [ ] **Same as v0.3.0**: the same sound, and Stretch and Cycle do as much as before.
- [ ] **No clicks**: LFO Amt up with SINE, then SQUARE, then Run TRIG with quick repeated notes.
- [ ] **LFO 2 AMT**: Str Amt up, the stretch speeds up and drags. Cyc Amt up, the metallic ring sweeps.
- [ ] **RESAMPLE**: 2 BARS, REC, play. It says OK, and the WAV is in RESAMPLES and sounds the same.
- [ ] **FILTER**: Cutoff down darkens it. **LFO 1 AMT**: LFO Amt up, the filter moves with the beat; Env Amt up, each hit starts bright and closes.

- [ ] **Loads** in SXL's instrument selector; the test break plays.
- [ ] **Browsing**: on the SAMPLE page, does Place list the folders on your card? Step to a folder and load a WAV.
- [ ] **A resample**: save one as a WAV on the card, open its folder: it is there.
- [ ] **Browsing while a pattern plays**: no crackles while a sample loads.
- [ ] **Screen**: three big controls a page, and K1, K2, K3 move those three.
- [ ] **Fit**: a 2-bar break, Fit 2 BARS: loops in time at a new tempo.
- [ ] **Stretch** 50 %, 200 %, 800 %, and turned while playing. Cycle down for the metallic ring.
- [ ] **CPU**: POLY, Key Track on, 4 notes held with a pattern playing. (MONO is much lighter.)
- [ ] **Save and reload** the project: same sample, same settings.

## CPU

About 0.5 % of real time for four pitched notes on a Cortex-A78. The MPC Sample's processor is much slower; only the hardware test gives the real figure.
