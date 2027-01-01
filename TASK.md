Twisted-Timestretch

TASK: Make an Akaizer-style live timestretch effect for my Akai MPC Sample as a Knob FX plugin.

- Repo: TwistedGenetics/Twisted-Timestretch. Keep the existing Mac/AU version working.
- Target: stock firmware 1.4 or later, using Akai's official SDK: github.com/inmusic-software/mpc-plugin-builder-sdk. Read AGENTS.md and docs/knob-fx.md first.
- Limits: effect only, no custom screen, six controls (K1-K3, plus three with SHIFT).
- Sound: the metallic, grainy 90s Akai cyclic stretch used on jungle vocals and breaks. Not a smooth modern stretch.
- It's a live effect, so it can't see the whole sample. Capture incoming audio into a buffer and play it back stretched by repeating cycles. Confirm from the SDK docs whether a tail can carry on after the pad stops, and tell me plainly what isn't possible.
- Suggested controls: K1 Stretch, K2 Cycle Length, K3 Mix. SHIFT: K1 Pitch, K2 Capture Length (tempo-synced if the SDK allows), K3 Freeze.
- UPDATE 2026-12-31 (Jamie): use the same stretch engine as the other apps, not a rewrite; the sound must not change. Later the same day: make it sound like Choppage and the Twisted Tracker, so it uses Choppage's live grains. (Replaces: reuse where it suits / don't copy the original.)
- Check: buffer limits, no crashes at extreme settings, no unwanted clicks, safe output level, CPU use, and that Resample Pad can print the result.
- Test in the SDK's host simulator and run its validator.
- Build on GitHub-hosted runners. I don't install compilers on my MacBook.

UPDATE 2026-12-31: plan and controls approved. Also wanted: an instrument version for SXL.

Build it and give me a test release with microSD install steps and a short test checklist. Don't claim it works on hardware until I've tested it.
