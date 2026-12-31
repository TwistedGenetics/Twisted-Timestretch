// Stretch Sampler for the Akai MPC Sample (MPC SXL): the Mac plug-in's stretch
// engine as an instrument. It plays WAVs from anywhere on the card (browser.h)
// and stretches the whole sample as it plays, so Stretch, Cycle and Pitch can be
// turned while a note sounds.
//
// Parameters are in screen order, three to a page (K1 K2 K3). Ids, order and
// the uid are permanent once projects use them: append new ones at the end.

#include "browser.h"

#include <array>

using namespace mpc;

namespace {
enum Params {
  kStretch, kCycle, kPitch,     // STRETCH
  kPlace, kFolder, kSample,     // SAMPLE
  kStart, kEnd, kReverse,       // TRIM
  kPlay, kVoicing, kFit,        // PLAY
  kKeyTrack, kRoot, kFine,      // KEYS
  kAttack, kVelocity, kVolume,  // LEVEL
  kNumParams
};
enum { kOneShot, kGate, kLoop };
using browse::kRate;
constexpr float kFitBeats[] = {0, 1, 2, 4, 8, 16, 32};

float limit(float x) {
  const float a = std::fabs(x);
  if (a <= 0.8f) return x;
  const float s = 0.8f + 0.17f * std::tanh((a - 0.8f) * (1.f / 0.17f));
  return x < 0.f ? -s : s;
}
}  // namespace

class StretchSampler : public Plugin {
 public:
  static PluginInfo makeInfo() {
    PluginInfo i;
    i.name = "Stretch Sampler";
    i.vendor = "Twisted Genetics";
    i.uniqueId = MPC_FOURCC('T', 'G', 's', 's');
    i.version = 200;
    i.isInstrument = true;
    i.numInputs = 0;
    i.numOutputs = 2;
    return i;
  }

  StretchSampler()
      : Plugin(makeInfo()),
        browser_([this](int k) { return getNormalised(kPlace + k); },
                 [this](int k, float v) { setNormalised(kPlace + k, v); }, [this] { return getBool(kReverse); }) {
    // Stretch is parameter 0, which the host nudges on every load: it is only
    // read inside process(), so that is silent. Units are part of the value text.
    addParam(logParam("stretch", "Stretch", 25, 2000, 200, "", 0));
    addParam(logParam("cycle", "Cycle", 20, 2000, 800, "", 0));
    addParam(intParam("pitch", "Pitch", -24, 24, 0));
    // Positions in lists that change with the card: the browser reads and moves
    // them, and a project stores the file's path instead (saveExtraState).
    addParam(floatParam("place", "Place", 0, 1, 0, "", 4));
    addParam(floatParam("folder", "Folder", 0, 1, 0, "", 4));
    addParam(floatParam("wav", "Sample", 0, 1, 0, "", 4));
    addParam(floatParam("start", "Start", 0, 100, 0, "", 0));
    addParam(floatParam("end", "End", 0, 100, 100, "", 0));
    addParam(boolParam("reverse", "Reverse", false));
    addParam(choiceParam("play", "Play", {"ONE SHOT", "GATE", "LOOP"}, kOneShot));
    addParam(choiceParam("voicing", "Voices", {"MONO", "POLY"}, 0));
    addParam(choiceParam("fit", "Fit", {"OFF", "1 BEAT", "2 BEATS", "1 BAR", "2 BARS", "4 BARS", "8 BARS"}, 0));
    addParam(boolParam("keytrack", "Key Track", false));
    addParam(intParam("root", "Root", 0, 127, 60));
    addParam(floatParam("fine", "Fine", -100, 100, 0, "", 0));
    addParam(floatParam("attack", "Attack", 0, 500, 0, "", 0, 0.5f));
    addParam(floatParam("velocity", "Velocity", 0, 100, 30, "", 0));
    addParam(floatParam("volume", "Volume", 0, 100, 75, "", 0));
    if (numParams() != kNumParams) mpc::log("StretchSampler: parameter count mismatch");
    browser_.begin();
  }
  ~StretchSampler() override {
    browser_.stop();
  }

  void reset() override {
    for (Voice &v : v_) { v.live.reset(); v.key = -1; finish(v); }
    vol_ = volume();
  }

  // The project remembers the sample by where it is on the card, so adding
  // files doesn't change what a project plays.
  void saveExtraState(std::vector<uint8_t> &out) override {
    const std::string p = browser_.saved();
    out.assign(p.begin(), p.end());
  }
  void loadExtraState(const uint8_t *d, size_t n) override { browser_.restore(std::string((const char *)d, n)); }

  void process(ProcessContext &ctx) override {
    browser_.tick();
    if (browser_.takeChanged()) requestDisplayUpdate();
    if (ctx.transport.valid && ctx.transport.tempoValid && ctx.transport.bpm > 20) bpm_ = ctx.transport.bpm;
    set_.cycleLength = clamp((int)std::lround(get(kCycle)), 20, akaizer::LiveStretch::kMaxCycle);
    set_.cycleFrequency = akaizer::linkedFrequency(set_.cycleLength);
    knobStretch_ = std::lround(get(kStretch));
    semis_ = getInt(kPitch) + get(kFine) * 0.01;
    const float volTo = volume(), volStep = (volTo - vol_) / (float)std::max(1, ctx.numFrames);

    int ev = 0;
    for (int i = 0; i < ctx.numFrames; ++i) {
      while (ev < ctx.numMidiEvents && ctx.midi[ev].sampleOffset <= i) midi(ctx.midi[ev++]);
      float l = 0, r = 0;
      for (Voice &v : v_) {
        if (!v.on) continue;
        akaizer::Settings s = set_;
        s.stretchPercent = v.fitBeats > 0
            ? std::min(2000.0, std::max(25.0, v.fitBeats * 60.0 / bpm_ * kRate / (double)v.window * 100.0)) : knobStretch_;
        const double st = clamp(semis_ + v.keySemis, -36.0, 36.0);
        int16_t a, b;
        v.live.next(s, st, kRate, v.loop, a, b);
        v.fade = std::min(1.f, v.fade + v.fadeStep);
        const float g = v.gain * v.fade * (1.f / 32768.f);
        l += a * g;
        r += b * g;
        if (!v.live.sounding()) { finish(v); v.key = -1; }
      }
      vol_ += volStep;
      ctx.outputs[0][i] = limit(l * vol_);
      ctx.outputs[1][i] = limit(r * vol_);
    }
    vol_ = volTo;
  }

  bool formatValue(int index, float v, std::string &out) override {
    char b[24];
    const int n = (int)std::lround(v);
    switch (index) {
      case kStretch: case kStart: case kEnd: case kVelocity: case kVolume: std::snprintf(b, sizeof(b), "%d%%", n); break;
      case kCycle: std::snprintf(b, sizeof(b), "%d", n); break;
      case kPitch: std::snprintf(b, sizeof(b), n > 0 ? "+%d st" : "%d st", n); break;
      case kFine: std::snprintf(b, sizeof(b), n > 0 ? "+%d ct" : "%d ct", n); break;
      case kAttack: std::snprintf(b, sizeof(b), "%d ms", n); break;
      case kRoot: {
        static const char *names[] = {"C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"};
        std::snprintf(b, sizeof(b), "%s%d", names[n % 12], n / 12 - 2);  // 60 = C3
        break;
      }
      case kPlace: out = browser_.placeText(); return true;
      case kFolder: out = browser_.folderText(); return true;
      case kSample: out = browser_.sampleText(); return true;
      default: return false;
    }
    out = b;
    return true;
  }

 private:
  struct Voice {
    akaizer::LiveStretch live;
    std::array<akaizer::Capture, 1> view;
    int key = -1;
    bool on = false, loop = false;
    float gain = 1.f, fade = 1.f, fadeStep = 1.f;
    double keySemis = 0;
    float fitBeats = 0;
    long long window = 1;
    browse::Loaded *from = nullptr;
    uint32_t age = 0;
  };

  float volume() const { const float x = get(kVolume) * 0.01f; return x * x * 1.6f; }

  void noteOn(int key, int vel) {
    browse::Loaded *smp = browser_.sample();
    if (!smp) return;
    const auto total = (long long)(smp->data.size() / 2);
    long long a = (long long)(get(kStart) * 0.01 * (double)total), b = (long long)(get(kEnd) * 0.01 * (double)total);
    if (b < a) std::swap(a, b);
    a = std::min(a, std::max(0LL, total - 64));
    b = std::max(b, std::min(total, a + 64));

    // The others stop laying grains; their last ones fade out by themselves.
    const bool poly = getInt(kVoicing) == 1;
    for (Voice &v : v_) if (v.on && (!poly || v.key == key)) stop(v);
    int held = 0;
    Voice *pick = nullptr, *old = nullptr;
    for (Voice &v : v_) {
      if (!v.on) { if (!pick) pick = &v; continue; }
      if (v.live.playing()) { ++held; if (!old || v.age < old->age) old = &v; }
    }
    if (held >= kPoly && old) stop(*old);
    if (!pick) { pick = &v_[0]; for (Voice &v : v_) if (v.age < pick->age) pick = &v; }

    Voice &v = *pick;
    v.live.reset();
    finish(v);
    v.from = smp;
    smp->users.fetch_add(1, std::memory_order_acq_rel);
    akaizer::Capture &c = v.view[0];
    c.view = smp->data.data() + a * 2;
    c.frames = total - a;  // grains read past End and fade out, so End never clicks
    c.window = v.window = b - a;
    c.recording = false;
    v.key = key;
    v.on = true;
    v.loop = getInt(kPlay) == kLoop;
    v.keySemis = getBool(kKeyTrack) ? key - getInt(kRoot) : 0;
    v.fitBeats = kFitBeats[clamp(getInt(kFit), 0, 6)];
    const float soft = 1.f - vel * (1.f / 127.f), amt = get(kVelocity) * 0.01f;
    v.gain = (1.f - amt * soft) * (1.f - 0.5f * amt * soft);
    const float at = get(kAttack) * 0.001f * (float)kRate;
    v.fade = at < 1.f ? 1.f : 0.f;
    v.fadeStep = at < 1.f ? 1.f : 1.f / at;
    v.age = ++clock_;
    v.live.start(&c);
    v.live.setEnd(c.window);
  }

  void finish(Voice &v) {
    v.on = false;
    if (v.from) v.from->users.fetch_sub(1, std::memory_order_acq_rel);
    v.from = nullptr;
  }
  void stop(Voice &v) { v.live.stop(); v.key = -1; v.loop = false; }

  void midi(const MidiEvent &e) {
    if (e.isNoteOn()) noteOn(e.note(), e.velocity());
    else if (e.isNoteOff()) {
      if (getInt(kPlay) != kOneShot) for (Voice &v : v_) if (v.on && v.key == e.note()) stop(v);
      for (Voice &v : v_) if (v.on && v.loop && v.key == e.note()) stop(v);  // (Play changed while held)
    } else if (e.isAllNotesOff()) {
      for (Voice &v : v_) if (v.on) stop(v);
    }
  }

  static constexpr int kPoly = 4;
  std::array<Voice, 8> v_;  // 4 playing, the rest fading out
  akaizer::Settings set_;
  double knobStretch_ = 200, semis_ = 0, bpm_ = 120;
  float vol_ = 0.9f;
  uint32_t clock_ = 0;
  browse::Browser browser_;  // last: its thread stops before anything it uses goes
};

MPC_PLUGIN_ENTRY(StretchSampler)
