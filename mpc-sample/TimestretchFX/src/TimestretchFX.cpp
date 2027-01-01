// Twisted Timestretch for the Akai MPC Sample (Knob FX): Choppage's live Akai
// stretch (Source/Engine/AkaiGrains.h) on incoming audio.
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
// IN TIME is Choppage's mode of that name: no capture, the grain sound on
// whatever is playing, without slowing it down. Stretch sets how strong.
//
//   in -> capture buffers -> akaizer::StretchVoice -> mix -> out
//      -> ring -> AkaiGrains::tickInTime ---------> mix
//
// Parameter ids, order and the uid are permanent once projects use them:
// append new parameters at the end.

#include "mpc_plugin.h"

#include "../../../Source/Engine/StretchVoice.h"

#include <array>

using namespace mpc;

namespace {
// Beats per Capture setting; bars use the time signature.
const char *kLenNames[] = {"1/16", "1/8", "1/4", "1/2", "1 BAR", "2 BARS", "HIT", "PHRASE", "IN TIME"};
constexpr float kBeats[] = {0.25f, 0.5f, 1.f, 2.f, -1.f, -2.f};
constexpr int kNumLens = 9;
// HIT: each hit is captured whole and stretched to its end; the next hit takes
// over. PHRASE: the same, but only silence ends it (vocals, whole fills).
constexpr int kHit = 6, kPhrase = 7, kInTime = 8;
constexpr int kMaxCycle = 2000;
constexpr long long kRing = 1 << 16;        // IN TIME looks back 1.5 s at most
constexpr double kRate = 44100.0;           // the MPC's fixed rate
constexpr long long kMaxWindow = 9 * 44100; // 2 bars down to 54 BPM; longer ones halve
constexpr long long kMargin = 2 * 2 * 2000 + 64;  // a grain, an octave up
constexpr int kGateHold = 2646;             // 60 ms of quiet ends a sound
constexpr int kHitGap = 2646;               // hits closer than 60 ms count as one
constexpr float kPeakFall = 0.99962f;       // a 60 ms memory of how loud it just was
constexpr float kOpen = 0.003f, kClose = 0.001f;

// (NaN and silly levels from a broken plugin upstream never get in)
// Transparent up to full scale less a little, soft above it: hot drums keep
// their shape, and nothing leaves over 1.
float limit(float x) {
  const float a = std::fabs(x);
  if (a <= 0.9f) return x;
  const float s = 0.9f + 0.1f * std::tanh((a - 0.9f) * 10.f);
  return x < 0.f ? -s : s;
}
float tame(float x) { return x > -4.f && x < 4.f ? x : 0.f; }

// Captured audio, interleaved stereo.
struct Capture {
  std::vector<float> data;
  long long frames = 0, window = 0;
  bool recording = false;
  void push(float l, float r) {
    if (!recording) return;
    data[(size_t)(frames * 2)] = l;
    data[(size_t)(frames * 2 + 1)] = r;
    if ((size_t)(++frames * 2 + 1) >= data.size()) recording = false;
  }
};
// A capture and the grains reading it.
struct Take {
  Capture cap;
  akaizer::StretchVoice<float> voice;
};
}  // namespace

class TimestretchFX : public Plugin {
 public:
  enum Params { kStretch, kCycle, kMix, kPitch, kCapture, kFreeze, kNumParams };

  static PluginInfo makeInfo() {
    PluginInfo i;
    i.name = "Twisted Timestretch";
    i.vendor = "Twisted Genetics";
    i.uniqueId = MPC_FOURCC('T', 'G', 't', 's');
    i.version = 200;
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
    for (auto &t : takes_) t.cap.data.assign((size_t)((kMaxWindow + kMargin) * 2), 0.f);
    ring_.assign((size_t)(kRing * 2), 0.f);
  }

  void reset() override {
    for (auto &t : takes_) { t.cap.recording = false; t.cap.frames = 0; t.voice.reset(); }
    std::fill(ring_.begin(), ring_.end(), 0.f);
    now_ = 0;
    inTime_.reset();
    inTimeCycle_ = 0;
    cur_ = nullptr;
    left_ = 0;
    quiet_ = kGateHold;
    peak_ = 0.f;
    since_ = 0;
    frozen_ = false;
    mix_ = get(kMix) * 0.01f;
  }

  void process(ProcessContext &ctx) override {
    const double stretch = std::lround(get(kStretch)) * 0.01;
    const int cycle = clamp((int)std::lround(get(kCycle)), 20, kMaxCycle);
    const double rate = std::exp2(getInt(kPitch) / 12.0);
    const bool freeze = getBool(kFreeze);
    const int mode = getInt(kCapture);
    const bool whole = mode == kHit || mode == kPhrase, inTime = mode == kInTime;
    const long long window = windowFrames(ctx.transport);
    const float mixTo = get(kMix) * 0.01f;
    const float mixStep = (mixTo - mix_) / (float)std::max(1, ctx.numFrames);

    const float *inL = ctx.inputs[0], *inR = ctx.inputs[1];
    float *outL = ctx.outputs[0], *outR = ctx.outputs[1];

    if ((frozen_ && !freeze) || (inTime != wasInTime_)) {  // let go: the loop rings out, listen again
      if (cur_) cur_->voice.stop();
      cur_ = nullptr;
      left_ = 0;
      frozen_ = false;
    }
    wasInTime_ = inTime;
    if (inTime && freeze && !frozen_) grabBeat();  // Freeze IN TIME: hold the last beat
    frozen_ = freeze && cur_ != nullptr;
    if (cycle != inTimeCycle_) {
      inTimeCycle_ = cycle;
      inTime_.setup(cycle, akaizer::grainsPerSecond(cycle), kRate);
    }
    const double ahead = rate > 1.0 ? 2.0 * cycle * (rate - 1.0) + 2.0 : 0.0;  // pitched up, it reads ahead

    for (int i = 0; i < ctx.numFrames; ++i) {
      const float dl = inL[i], dr = inR[i];
      const float sl = tame(dl), sr = tame(dr);

      // ---- is anything playing? ----
      const float level = std::max(std::fabs(sl), std::fabs(sr));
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
      if (!frozen_ && !inTime) {
        if (left_ > 0) --left_;
        if (onset || (sound && left_ == 0)) begin(window);
        if (freeze) frozen_ = cur_ != nullptr;
      }
      for (Take &t : takes_) t.cap.push(sl, sr);
      ring_[(size_t)((now_ & (kRing - 1)) * 2)] = sl;
      ring_[(size_t)((now_ & (kRing - 1)) * 2 + 1)] = sr;
      // The sound is over: that is the whole capture. Play it to its end.
      if (whole && !wasQuiet && !sound && cur_ && cur_->cap.recording) {
        Capture &c = cur_->cap;
        c.recording = false;
        c.window = std::max(512LL, c.frames - kGateHold);
        cur_->voice.setEnd(c.window);
        left_ = 0;
      }

      if (frozen_ && !cur_->voice.playing()) cur_->voice.start(cur_->cap.data.data(), cur_->cap.window);
      float wetL = 0.f, wetR = 0.f;
      for (Take &t : takes_) {
        if (!t.voice.sounding()) continue;
        float l, r;
        t.voice.next(cycle, stretch, rate, kRate, t.cap.frames, t.cap.recording, frozen_ && &t == cur_, l, r);
        wetL += l;
        wetR += r;
      }
      if (inTime && !frozen_ && (double)now_ >= ahead) inTime_.tickInTime((double)now_ - ahead, stretch);
      if (inTime_.active()) {
        for (int ch = 0; ch < 2; ++ch) {
          const float v = inTime_.sample([this, ch](double p) {
            const auto k = (long long)p;
            const float a = ring_[(size_t)((k & (kRing - 1)) * 2 + ch)];
            const float b = k < now_ ? ring_[(size_t)(((k + 1) & (kRing - 1)) * 2 + ch)] : a;
            return a + (b - a) * (float)(p - (double)k);
          });
          (ch == 0 ? wetL : wetR) += v;
        }
        inTime_.advance(rate);
      }
      ++now_;
      wetL = limit(wetL);
      wetR = limit(wetR);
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
    if (getInt(kCapture) == kHit || getInt(kCapture) == kPhrase) return kMaxWindow;  // until it goes quiet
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

  Take *freeTake() {
    for (size_t k = 1; k <= takes_.size(); ++k) {
      Take &t = takes_[(next_ + k) % takes_.size()];
      if (&t != cur_ && !t.voice.sounding()) { next_ = (next_ + k) % takes_.size(); return &t; }
    }
    return nullptr;
  }

  void begin(long long window) {
    if (cur_) cur_->voice.stop();  // its last grains fade out by themselves
    Take *t = freeTake();
    if (!t) return;  // (try again on the next sample)
    t->cap.frames = 0;
    t->cap.window = window;
    t->cap.recording = true;
    t->voice.start(t->cap.data.data(), window);
    cur_ = t;
    left_ = window;
    since_ = 0;
  }

  void grabBeat() {
    const long long n = std::min({(long long)(60.0 / bpm_ * kRate), kRing - 1, now_});
    if (n < 512) return;
    Take *t = freeTake();
    if (!t) return;
    for (long long k = 0; k < n; ++k) {
      const size_t from = (size_t)(((now_ - n + k) & (kRing - 1)) * 2);
      t->cap.data[(size_t)(k * 2)] = ring_[from];
      t->cap.data[(size_t)(k * 2 + 1)] = ring_[from + 1];
    }
    t->cap.frames = t->cap.window = n;
    t->cap.recording = false;
    t->voice.start(t->cap.data.data(), n);
    cur_ = t;
  }

  std::array<Take, 5> takes_;
  Take *cur_ = nullptr;
  std::vector<float> ring_;  // the last 1.5 s, for IN TIME
  long long now_ = 0;
  bc::AkaiGrains inTime_;
  int inTimeCycle_ = 0;
  bool wasInTime_ = false;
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
