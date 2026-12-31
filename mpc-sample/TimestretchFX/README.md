# Twisted Timestretch for the Akai MPC Sample

The Mac plug-in's stretch engine as a live **Knob FX** for stock firmware 1.4.0 or later, built with [Akai's official SDK](https://github.com/inmusic-software/mpc-plugin-builder-sdk).

**Status: test release. Passes Akai's simulator and validator and our own tests; not yet confirmed on a real MPC Sample.**

There is also an instrument that stretches whole WAVs, for MPC SXL: [Stretch Sampler](../StretchSampler/README.md).

Install steps: [INSTALL.txt](../INSTALL.txt) (also in the zip).

## Same sound as the Mac plug-in

`Source/Engine/AkaizerLive.h` does the same sums as `Akaizer.cpp`, one sample at a time instead of a whole file at a time, and `mpc-sample/test/live_exact.cpp` checks that the two give **identical samples** for 175 combinations of cycle length, stretch and pitch. `Akaizer.cpp` and the Mac plug-in are unchanged.

## Controls

| Knob | Normal | With SHIFT |
|---|---|---|
| K1 | **Stretch** 100–800 % | **Pitch** ±12 semitones |
| K2 | **Cycle** 20–2000 samples (short = metallic, long = choppy). Cycle Freq is linked, as in the original | **Capture** HIT (default), PHRASE, or 1/16 to 2 bars |
| K3 | **Mix** 0–100 % | **Freeze** Off / On |

**HIT**: play a snare and the whole stretched snare comes out, however long it takes. The next hit starts over, even while the last still rings. **PHRASE** is the same, but only silence ends it: for vocals and whole fills. Both record up to 9 s.

With a length, a capture starts when sound arrives after silence and is stretched straight away. Every Capture length a new one takes over, so it stays with the beat. When the sound stops, the last capture plays on to its stretched end. **Freeze** holds the current capture and loops it.

## What a live effect can't do

- **Speed up** (below 100 %): it would need audio that hasn't arrived.
- **Stretch everything that goes in**: at 200 %, a sound that never stops can only be heard in part, before the next capture takes over. Use HIT or PHRASE on separate sounds, a longer Capture, Freeze, or stop the source and let it play out.
- **Know when a pad is hit**: effects get no MIDI on the MPC, so it listens for sound after 60 ms of quiet.
- **Pitch up with no delay**: repitching up reads ahead, so the start waits (36 ms at +12 with Cycle 800). At 0 and below there is no real delay.

## Test checklist (on the MPC Sample)

Save your project first.

- [ ] **Loads** at the bottom of FX Select; six knobs show the right names and values.
- [ ] **Sound**: a break at 200 %, Cycle 800. Then Cycle down to 250 for the metallic ring. Same character as the Mac plug-in?
- [ ] **CPU**: Stretch 800, Pitch +12, Cycle 20 with a full pattern playing. No crackles or dropouts.
- [ ] **Tail**: one-shot vocal at 400 %. Hit and let go: does the stretch play to its end, or get cut?
- [ ] **HIT**: one snare at 300 %, Mix 100: the whole stretched snare plays. Then resample it to a new pad.
- [ ] **Timing**: Capture 1/4 on a loop at your project tempo: every beat restarts on time.
- [ ] **Freeze**: on while a break plays: it loops. Stop the pad: it keeps looping. Off: it stops.
- [ ] **Resample / Flatten**: print a stretched hit. Is the whole stretch in the new sample? Try Flatten's Tail field, and Freeze while resampling.
- [ ] **Save and reload** the project: settings come back.

## CPU

About 0.35 % of real time on a Cortex-A78 in Akai's simulator, half of Akai's own Cathedral example. The MPC Sample's processor is much slower; only the hardware test gives the real figure.
