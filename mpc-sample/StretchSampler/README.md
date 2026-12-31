# Stretch Sampler for the Akai MPC Sample

The Akai stretch as an instrument for [MPC SXL](https://mpcsxl.com): pick any WAV on the card, play it from the pads, stretch the whole sample. (Akai's stock firmware takes effect plugins only; the [Knob FX version](../TimestretchFX/README.md) runs there.)

**Status: test release. Passes Akai's simulator and our own tests; this version is not yet confirmed on a real MPC Sample.**

Install steps: [INSTALL.txt](INSTALL.txt) (also in the zip). A test break is included.

## Pages

| Page | K1 | K2 | K3 |
|---|---|---|---|
| 1 STRETCH | Stretch 25-2000 % | Cycle 20-2000 | Pitch ±24 |
| 2 SAMPLE | Place | Folder | Sample |
| 3 QUICK | Engine: Akaizer, Choppage | LFO Cut | Env Cut |
| 4 TRIM | Start | End | Reverse |
| 5 PLAY | Play: ONE SHOT, GATE, LOOP | Voices: MONO, POLY (4) | Fit: OFF, 1 beat to 8 bars |
| 6 KEYS | Key Track Off / On | Root | Fine |
| 7 LEVEL | Attack | Velocity | Volume |
| 8 FILTER | Filter: OFF, LP 24 (default), LP 12, BAND, HIGH | Cutoff | Reso |
| 9 ENV | E Attack | E Decay | E Sustain |
| 10 ENV MORE | E Release | E Trig | E Loop |
| 11 LFO 1, 12 LFO 2 | Shape | Rate | Run |
| 13 LFO EXTRA | L1 Phase | L2 Phase | Fade In |
| 14-19 MATRIX 1-6 | Source | Dest | Amount |
| 20 MY PRESETS | My Preset | Load/Save | Name |

- **Engine**: Akaizer is the Mac plug-in's own engine, as in v0.1 and v0.2. Choppage is the one in Choppage, used by v0.3 and v0.4: cleaner in stereo and a little quieter. It applies from the next note.
- **LFO Cut** and **Env Cut** let LFO 1 and the envelope move the filter without the matrix. They close it from wherever Cutoff is, so you hear them even with it wide open.
- **Place** is a top-level folder on the card, CARD (loose WAVs at the top), or MY WAVS (the plugin's own `data/Samples`). **Folder** steps through every folder inside it that has WAVs; one with more than 32 is split into banks ("Kicks 1", "Kicks 2"). **Sample** loads as you stop turning.
- A new WAV saved into the open folder appears within a few seconds, without a restart. It has to be a WAV file on the card: a resample that is only in an unsaved project isn't one yet.
- WAVs up to 40 MB (nearly 4 minutes of 16-bit stereo), 8 to 32 bit, any sample rate. CAN'T READ, TOO BIG and MISSING say what's wrong.
- **Fit** sets the stretch so the sample lasts that long at the project's tempo (4 beats to the bar). OFF uses the Stretch knob.
- **Pitch** doesn't change the length.
- **Key Track** off: every pad plays the sample at its own pitch. On: pads play it chromatically around Root (60 = C3).
- Stretch, Cycle and Pitch can be turned while a note sounds. Sample, the TRIM page and the PLAY page apply from the next note.
- A project remembers where its sample is on the card, so adding files doesn't change old projects. Don't move or rename a WAV that a project uses.

## LFOs, envelope and matrix

For the filter, turn LFO Cut or Env Cut on QUICK. For anything else, use a MATRIX page: it needs a source, a destination and an amount.

- **Sources**: LFO 1, LFO 2, Env, Velocity, Key, Wheel, Pressure, Random (new for each note).
- **Destinations**: Cutoff, Reso, Pitch, Volume, Stretch, Cycle, Start (set as the note starts), and the two LFO speeds.
- **Run**, for each LFO: Free, Trig (restarts with each note) and One Shot run in Hz; Sync (locked to the song), Sync Trg and Sync One run in beats, 8 bars to 1/64 with dotted and triplet times.
- **E Trig**: Every restarts the envelope with each note; First lets it carry on when notes overlap. **E Loop** repeats attack and decay.
- Sending something to Cutoff or Reso turns the filter on (LP 24) if it is OFF.
- With Cutoff fully up and nothing sent anywhere, the filter is out of the way: the sound is exactly the bare stretch.

## Presets

On MY PRESETS pick a slot (1 to 32) and a Name, turn **Load/Save** right to SAVE, and leave it there until it says SAVED. LOAD is to the left. AUTO names it after the sample.

- A preset keeps every setting and where the sample is on the card, not the audio itself.
- If the sample has gone, all the settings still load and Sample says MISSING. Pick another and it plays with those settings; save again to keep it.
- Each is a small text file in the plugin's `data` folder on the card. Keep that folder when you update.

## The two engines

The test checks Akaizer against the Mac plug-in's own file render at 50 to 500 %, two cycles and three pitches: every sample is the same. It checks Choppage against Choppage's own code: within -130 dB. v0.3.0 and v0.4.0 had only the Choppage engine, so projects made with them open with Akaizer: set Engine to Choppage to have them back as they were. (Files that aren't 44.1 kHz are converted to it when they load.)

## Test checklist (on the MPC Sample)

Save your project first.

- [ ] **Loads** in SXL's instrument selector; the test break plays.
- [ ] **Browsing**: on the SAMPLE page, does Place list the folders on your card? Step to a folder and load a WAV.
- [ ] **A resample**: save one as a WAV on the card, open its folder: it is there.
- [ ] **Browsing while a pattern plays**: no crackles while a sample loads.
- [ ] **Screen**: three big controls a page, and K1, K2, K3 move those three.
- [ ] **Fit**: a 2-bar break, Fit 2 BARS: loops in time at a new tempo.
- [ ] **Stretch** 50 %, 200 %, 800 %, and turned while playing. Cycle down for the metallic ring.
- [ ] **Sound**: Engine Akaizer: is it the sound you had in v0.2?
- [ ] **SAMPLE page**: do K1, K2 and K3 move Place, Folder and Sample?
- [ ] **LFO**: Source 1 LFO 1, Dest 1 Cutoff, Amount +60 %, L1 Run Sync, 1/8: in time with the song?
- [ ] **Presets**: save one, restart SXL, load it: same sample, same settings?
- [ ] **CPU**: POLY, Key Track on, 4 notes held with a pattern playing. (MONO is much lighter.)
- [ ] **Save and reload** the project: same sample, same settings.

## CPU

About 3 % of real time (Akaizer), 1 % (Choppage) for four pitched notes with the filter moving on a Cortex-A78. The MPC Sample's processor is much slower; only the hardware test gives the real figure.
