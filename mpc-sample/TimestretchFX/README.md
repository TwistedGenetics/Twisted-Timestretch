# Twisted Timestretch for the Akai MPC Sample

Choppage's live Akai stretch as a **Knob FX** for stock firmware 1.4.0 or later, built with [Akai's official SDK](https://github.com/inmusic-software/mpc-plugin-builder-sdk).

**Status: test release. Passes Akai's simulator and validator and our own tests; v0.1 ran on a real MPC Sample; this version is not yet confirmed there.**

There is also an instrument that stretches whole WAVs, for MPC SXL: [Stretch Sampler](../StretchSampler/README.md).

Install steps: [INSTALL.txt](../INSTALL.txt) (also in the zip).

## Same sound as Choppage

From v0.2.0 it uses Choppage's live Akai grains (`Source/Engine/AkaiGrains.h`), the ones behind its AKAIZE pad and slice STRETCH. The test compares it with Choppage's own code, in stereo, over 48 settings each of STRETCH and IN TIME: within -140 dB. The Twisted Tracker's Akaizer play mode is the same scheme with the same window and spacing, without the levelling.

Before v0.2.0 it copied the original Akaizer's file render, quirks included. On stereo that swaps left and right on every other grain at some stretches (200, 300 and 400 % among them), and it came out 1 to 3 dB hotter. The Mac plug-in and `Akaizer.cpp` still render that way, faithful to the original.

## Controls

| Knob | Normal | With SHIFT |
|---|---|---|
| K1 | **Stretch** 100–800 % | **Pitch** ±12 semitones |
| K2 | **Cycle** 20–2000 samples (short = metallic, long = choppy). Cycle Freq is linked, as in the original | **Capture** HIT (default), PHRASE, IN TIME, or 1/16 to 2 bars |
| K3 | **Mix** 0–100 % | **Freeze** Off / On |

**HIT**: play a snare and the whole stretched snare comes out, however long it takes. The next hit starts over, even while the last still rings. **PHRASE** is the same, but only silence ends it: for vocals and whole fills. Both record up to 9 s.

**IN TIME** is Choppage's mode of that name: the metallic grain sound on whatever is playing, without slowing it down, so a whole break stays on the beat and nothing is skipped. Stretch sets how strong it is; Pitch moves only the grains. Freeze holds the last beat.

With a length, a capture starts when sound arrives after silence and is stretched straight away. Every Capture length a new one takes over, so it stays with the beat. When the sound stops, the last capture plays on to its stretched end. **Freeze** holds the current capture and loops it.

## What a live effect can't do

- **Speed up** (below 100 %): it would need audio that hasn't arrived.
- **Stretch everything that goes in**: at 200 %, a sound that never stops can only be heard in part, before the next capture takes over. Use IN TIME for whole breaks, HIT or PHRASE on separate sounds, a longer Capture, Freeze, or stop the source and let it play out.
- **Know when a pad is hit**: effects get no MIDI on the MPC, so it listens for sound after 60 ms of quiet.
- **Pitch up with no delay**: repitching up reads ahead, so the start waits (36 ms at +12 with Cycle 800). At 0 and below there is no real delay.

## Test checklist (on the MPC Sample)

Save your project first.

- [ ] **Loads** at the bottom of FX Select; six knobs show the right names and values.
- [ ] **Sound**: a break at 200 %, Cycle 800. Then Cycle down to 250 for the metallic ring. Same character as Choppage and the Tracker at the same settings?
- [ ] **CPU**: Stretch 800, Pitch +12, Cycle 20 with a full pattern playing. No crackles or dropouts.
- [ ] **Tail**: one-shot vocal at 400 %. Hit and let go: does the stretch play to its end, or get cut?
- [ ] **HIT**: one snare at 300 %, Mix 100: the whole stretched snare plays. Then resample it to a new pad.
- [ ] **IN TIME**: a whole break at 300 %, Cycle 800, then 250: metallic, and still in time.
- [ ] **Timing**: Capture 1/4 on a loop at your project tempo: every beat restarts on time.
- [ ] **Freeze**: on while a break plays: it loops. Stop the pad: it keeps looping. Off: it stops.
- [ ] **Resample / Flatten**: print a stretched hit. Is the whole stretch in the new sample? Try Flatten's Tail field, and Freeze while resampling.
- [ ] **Save and reload** the project: settings come back.

## CPU

About 0.2 % of real time on a Cortex-A78 in Akai's simulator, less than a third of Akai's own Cathedral example. The MPC Sample's processor is much slower; only the hardware test gives the real figure.
