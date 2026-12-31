// Twisted Timestretch for the Akai MPC Sample (Knob FX): the Mac plug-in's
// stretch engine (Source/Engine), run live on incoming audio.
//
// Capture HIT (the default): play a snare, it is recorded, and the whole
// stretched snare comes out, however long that takes. Each new hit starts over.
//
// Capture by length: when sound arrives after silence, a capture starts and is
// stretched from its first sample as it is being recorded. Every Capture
// Length (tempo-synced) a new capture takes over, so it stays with the beat.
// When the sound stops, the last capture plays on to its stretched end.
// Freeze keeps the current capture and loops it.
//
//   in -> 16-bit -> capture buffers -> akaizer::LiveStretch -> mix -> out
//
// Parameter ids, order and the uid are permanent once projects use them:
// append new parameters at the end.

#include "mpc_plugin.h"

#include "../../../Source/Engine/AkaizerLive.h"

#include <array>

using namespace mpc;

namespace {
// Beats per Capture setting; bars use the time signature.
const char *kLenNames[] = {"1/16", "1/8", "1/4", "1/2", "1 BAR", "2 BARS", "HIT", "PHRASE"};
constexpr float kBeats[] = {0.25f, 0.5f, 1.f, 2.f, -1.f, -2.f};
constexpr int kNumLens = 8;
// HIT: each hit is captured whole and stretched to its end; the next hit takes
// over. PHRASE: the same, but only silence ends it (vocals, whole fills).
constexpr int kHit = 6;  // (PHRASE = 7)
constexpr double kRate = 44100.0;           // the MPC's fixed rate
constexpr long long kMaxWindow = 9 * 44100; // 2 bars down to 54 BPM; longer ones halve
constexpr long long kMargin = 2 * 2 * akaizer::LiveStretch::kMaxCycle + 64;  // a grain, an octave up
constexpr int kGateHold = 2646;             // 60 ms of quiet ends a sound
constexpr int kHitGap = 2646;               // hits closer than 60 ms count as one
constexpr float kPeakFall = 0.99962f;       // a 60 ms memory of how loud it just was
constexpr float kOpen = 0.003f, kClose = 0.001f;

int16_t toWord(float x) {
  if (!(x > -1.f)) return x <= -1.f ? -32768 : 0;  // (NaN -> 0)
  if (x >= 1.f) return 32767;
  return (int16_t)std::lrintf(x * 32767.f);
}
}  // namespace

class TimestretchFX : public Plugin {
 public:
  enum Params { kStretch, kCycle, kMix, kPitch, kCapture, kFreeze, kNumParams };

  static PluginInfo makeInfo() {
    PluginInfo i;
    i.name = "Twisted Timestretch";
    i.vendor = "Twisted Genetics";
    i.uniqueId = MPC_FOURCC('T', 'G', 't', 's');
    i.version = 120;
    i.tailSamples = 0;  // unknown: the capture times Stretch, endless with Freeze
    return i;
  }

  TimestretchFX() : Plugin(makeInfo()) {
    // Units are part of the value text (formatValue), so the unit label stays empty.
    // Parameter 0 is nudged by the host on every load: Stretch is only read
    // inside process(), so that is silent.
    addParam(logParam("stretch", "Stretch", 100.f, 800.f, 200.f, "", 0));
    addParam(logParam("cycle", "Cycle", 20.f, 2000.f, 800.f, "", 0));
    addParam(floatParam("mix", "Mix", 0.f, 100.f, 100.f, "", 0));
    addParam(intParam("pitch", "Pitch", -12, 12, 0, ""));
    addParam(choiceParam("capture", "Capture", std::vector<std::string>(kLenNames, kLenNames + kNumLens), kHit));
    addParam(boolParam("freeze", "Freeze", false));
    if (numParams() != kNumParams) mpc::log("TimestretchFX: parameter count mismatch");
    for (auto &c : caps_) c.data.assign((size_t)((kMaxWindow + kMargin) * 2), 0);
  }

  void reset() override {
    for (auto &c : caps_) { c.recording = false; c.frames = 0; }
    live_.reset();
    cur_ = nullptr;
    left_ = 0;
    quiet_ = kGateHold;
    peak_ = 0.f;
    since_ = 0;
    frozen_ = false;
    mix_ = get(kMix) * 0.01f;
  }

  void process(ProcessContext &ctx) override {
    akaizer::Settings s;
    s.stretchPercent = std::lround(get(kStretch));
    s.cycleLength = clamp((int)std::lround(get(kCycle)), 20, akaizer::LiveStretch::kMaxCycle);
    s.cycleFrequency = akaizer::linkedFrequency(s.cycleLength);
    const double semis = getInt(kPitch);
    const bool freeze = getBool(kFreeze);
    const int mode = getInt(kCapture);
    const bool whole = mode >= kHit;
    const long long window = windowFrames(ctx.transport);
    const float mixTo = get(kMix) * 0.01f;
    const float mixStep = (mixTo - mix_) / (float)std::max(1, ctx.numFrames);

    const float *inL = ctx.inputs[0], *inR = ctx.inputs[1];
    float *outL = ctx.outputs[0], *outR = ctx.outputs[1];

    if (frozen_ && !freeze) {  // let go: the loop rings out, listen again
      live_.stop();
      cur_ = nullptr;
      left_ = 0;
    }
    frozen_ = freeze && cur_ != nullptr;

    for (int i = 0; i < ctx.numFrames; ++i) {
      const float dl = inL[i], dr = inR[i];
      const int16_t wl = toWord(dl), wr = toWord(dr);

      // ---- is anything playing? ----
      const float level = std::max(std::fabs(dl), std::fabs(dr));
      const bool wasQuiet = quiet_ >= kGateHold;
      bool onset = false;
      if (wasQuiet) {
        if (level > kOpen) { quiet_ = 0; onset = true; }
      } else if (level > kClose) {
        quiet_ = 0;
      } else {
        ++quiet_;
      }
      const bool sound = quiet_ < kGateHold;
      // a new hit on top of a ringing one: suddenly twice as loud as just before
      ++since_;
      if (mode == kHit && since_ > kHitGap && level > 0.02f && level > 2.f * peak_) onset = true;
      peak_ = std::max(level, peak_ * kPeakFall);

      // ---- start a new capture: on a new sound, or when the last is full ----
      if (!frozen_) {
        if (left_ > 0) --left_;
        if (onset || (sound && left_ == 0)) begin(window);
        if (freeze) frozen_ = cur_ != nullptr;
      }
      for (auto &c : caps_) c.push(wl, wr);
      // The sound is over: that is the whole capture. Play it to its end.
      if (whole && !wasQuiet && !sound && cur_ && cur_->recording) {
        cur_->recording = false;
        cur_->window = std::max(512LL, cur_->frames - kGateHold);
        live_.setEnd(cur_->window);
        left_ = 0;
      }

      int16_t l, r;
      if (frozen_ && !live_.playing()) live_.start(cur_);
      live_.next(s, semis, kRate, frozen_, l, r);

      const float wetL = l * (1.f / 32768.f), wetR = r * (1.f / 32768.f);
      mix_ += mixStep;
      outL[i] = dl + (wetL - dl) * mix_;
      outR[i] = dr + (wetR - dr) * mix_;
      if (!(std::fabs(dl) < 8.f)) outL[i] = wetL * mix_;  // broken input: don't pass it on
      if (!(std::fabs(dr) < 8.f)) outR[i] = wetR * mix_;
    }
    mix_ = mixTo;
  }

  bool formatValue(int index, float v, std::string &out) override {
    char b[24];
    const int n = (int)std::lround(v);
    switch (index) {
      case kStretch:
      case kMix: std::snprintf(b, sizeof(b), "%d%%", n); break;
      case kCycle: std::snprintf(b, sizeof(b), "%d", n); break;
      case kPitch: std::snprintf(b, sizeof(b), n > 0 ? "+%d st" : "%d st", n); break;
      default: return false;
    }
    out = b;
    return true;
  }

 private:
  long long windowFrames(const Transport &t) {
    if (t.valid && t.tempoValid && t.bpm > 20.0 && t.bpm < 400.0) bpm_ = t.bpm;
    if (getInt(kCapture) >= kHit) return kMaxWindow;  // until it goes quiet
    double beats = kBeats[clamp(getInt(kCapture), 0, 5)];
    if (beats < 0) {
      const double bar = t.valid && t.timeSigNumerator > 0 && t.timeSigDenominator > 0
                             ? 4.0 * t.timeSigNumerator / t.timeSigDenominator : 4.0;
      beats *= -bar;
    }
    auto n = (long long)std::llround(beats * 60.0 / bpm_ * kRate);
    while (n > kMaxWindow) n /= 2;  // stays on the beat
    return std::max(n, 512LL);
  }

  void begin(long long window) {
    // A buffer no grain is still reading.
    akaizer::Capture *pick = nullptr;
    for (size_t k = 1; k <= caps_.size() && !pick; ++k) {
      akaizer::Capture &c = caps_[(size_t)(next_ + k) % caps_.size()];
      if (!live_.uses(&c)) { pick = &c; next_ = (next_ + k) % caps_.size(); }
    }
    if (!pick) return;  // (try again on the next sample)
    pick->frames = 0;
    pick->window = window;
    pick->recording = true;
    cur_ = pick;
    left_ = window;
    since_ = 0;
    live_.start(pick);
    live_.setEnd(window);
  }

  std::array<akaizer::Capture, 6> caps_;
  akaizer::LiveStretch live_;
  akaizer::Capture *cur_ = nullptr;
  size_t next_ = 0;
  long long left_ = 0;
  int quiet_ = kGateHold;
  long long since_ = 0;   // frames since the capture began
  float peak_ = 0.f;
  bool frozen_ = false;
  double bpm_ = 120.0;
  float mix_ = 1.f;
};

MPC_PLUGIN_ENTRY(TimestretchFX)
