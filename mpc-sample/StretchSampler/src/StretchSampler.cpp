// Stretch Sampler for the Akai MPC Sample (MPC SXL): the Akai stretch as an
// instrument, with two engines. Akaizer (AkaizerLive.h) is the Mac plug-in's,
// word for word, as in v0.1 and v0.2. Choppage (AkaiGrains.h) is Choppage's
// live one. It plays WAVs from anywhere on the card (browser.h)
// and stretches the whole sample as it plays, so Stretch, Cycle and Pitch can be
// turned while a note sounds.
//
// Two LFOs, an envelope and a filter, joined up by a six-slot matrix
// (../../shared/sxl_mod.h, the same LFOs as Rollers and Hoover). With nothing
// sent anywhere and the filter off, the sound is exactly the bare stretch.
//
// Parameters are in screen order, three to a page (K1 K2 K3). Ids, order and
// the uid are permanent once projects use them: append new ones at the end.

#include "dsp/svf.h"
#include "presets.h"
#include "../../shared/sxl_mod.h"

#include "../../../Source/Engine/AkaizerLive.h"
#include "../../../Source/Engine/StretchVoice.h"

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
  // v0.4.0
  kFilter, kCutoff, kReso,      // FILTER
  kEAttack, kEDecay, kESustain, // ENV
  kERelease, kETrig, kELoop,    // ENV MORE
  kL1Shape, kL1Rate, kL1Run,    // LFO 1
  kL2Shape, kL2Rate, kL2Run,    // LFO 2
  kL1Phase, kL2Phase, kFadeIn,  // LFO EXTRA
  kSlot0,                       // MATRIX 1-6: source, destination, amount
  kMySlot = kSlot0 + 18, kMyStore, kMyName,  // MY PRESETS
  // v0.5.0
  kEngine, kLfoCut, kEnvCut,    // QUICK
  kNumParams
};
enum { kOneShot, kGate, kLoop };
enum { kFiltOff, kLP24, kLP12, kBand, kHigh };
enum { kSrcOff, kSrcL1, kSrcL2, kSrcEnv, kSrcVel, kSrcKey, kSrcWheel, kSrcPress, kSrcRandom };
enum { kDstOff, kDstCutoff, kDstReso, kDstPitch, kDstVolume, kDstStretch, kDstCycle, kDstStart, kDstL1Rate, kDstL2Rate };
enum { kAkaizer, kChoppage };
constexpr int kSlots = 6, kEvery = 16;  // the matrix is worked out every 16 samples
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
    i.version = 500;
    i.isInstrument = true;
    i.numInputs = 0;
    i.numOutputs = 2;
    return i;
  }

  StretchSampler()
      : Plugin(makeInfo()),
        browser_([this](int k) { return getNormalised(kPlace + k); },
                 [this](int k, float v) { setNormalised(kPlace + k, v); }, [this] { return getBool(kReverse); },
                 [this] { myPresets(); }) {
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
    addParam(choiceParam("filter", "Filter", {"OFF", "LP 24", "LP 12", "BAND", "HIGH"}, kLP24));
    addParam(logParam("cutoff", "Cutoff", 40, 18000, 18000, "", 0));
    addParam(floatParam("reso", "Reso", 0, 100, 0, "", 0));
    addParam(floatParam("eattack", "E Attack", 0, 4000, 0, "", 0, 0.35f));
    addParam(logParam("edecay", "E Decay", 10, 8000, 400, "", 0));
    addParam(floatParam("esustain", "E Sustain", 0, 100, 0, "", 0));
    addParam(logParam("erelease", "E Release", 10, 8000, 300, "", 0));
    addParam(choiceParam("etrig", "E Trig", {"Every", "First"}, 0));
    addParam(boolParam("eloop", "E Loop", false));
    for (const char *n : {"1", "2"}) {
      const std::string id = std::string("l") + n, nm = std::string("L") + n;
      addParam(choiceParam((id + "shape").c_str(), (nm + " Shape").c_str(), {"Sine", "Tri", "Saw Up", "Saw Down", "Square", "S+H", "Random", "Pluck"}, 0));
      addParam(floatParam((id + "rate").c_str(), (nm + " Rate").c_str(), 0, 1, 0.5f, "", 3));
      addParam(choiceParam((id + "run").c_str(), (nm + " Run").c_str(), {"Free", "Trig", "One Shot", "Sync", "Sync Trg", "Sync One"}, sxl::kSync));
    }
    addParam(floatParam("l1phase", "L1 Phase", 0, 100, 0, "", 0));
    addParam(floatParam("l2phase", "L2 Phase", 0, 100, 0, "", 0));
    addParam(floatParam("fadein", "Fade In", 0, 4000, 0, "", 0, 0.4f));
    for (int i = 1; i <= kSlots; ++i) {
      const std::string k = std::to_string(i);
      addParam(choiceParam(("m" + k + "src").c_str(), ("Source " + k).c_str(), {"Off", "LFO 1", "LFO 2", "Env", "Velocity", "Key", "Wheel", "Pressure", "Random"}, 0));
      addParam(choiceParam(("m" + k + "dst").c_str(), ("Dest " + k).c_str(), {"Off", "Cutoff", "Reso", "Pitch", "Volume", "Stretch", "Cycle", "Start", "L1 Rate", "L2 Rate"}, 0));
      addParam(floatParam(("m" + k + "amt").c_str(), ("Amount " + k).c_str(), -100, 100, 0, "", 0));
    }
    addParam(intParam("myslot", "My Preset", 1, presets::kSlots, 1));
    addParam(choiceParam("mystore", "Load/Save", {"LOAD", "-", "SAVE"}, 1));
    addParam(choiceParam("myname", "Name", {"AUTO", "Break", "Amen", "Think", "Kick", "Snare", "Hats", "Fill", "Vocal", "Ragga", "Bass", "Stab", "Pad",
                                            "FX", "Dark", "Weird", "Tune 1", "Tune 2", "Tune 3", "Tune 4"}, 0));
    addParam(choiceParam("engine", "Engine", {"Akaizer", "Choppage"}, kAkaizer));
    addParam(floatParam("lfocut", "LFO Cut", -100, 100, 0, "", 0));
    addParam(floatParam("envcut", "Env Cut", -100, 100, 0, "", 0));
    l1_.id = 1u; l2_.id = 2u;
    if (numParams() != kNumParams) mpc::log("StretchSampler: parameter count mismatch");
    browser_.begin();
  }
  ~StretchSampler() override {
    browser_.stop();
  }

  void reset() override {
    for (Voice &v : v_) { v.live.reset(); v.old.reset(); v.key = -1; finish(v); }
    vol_ = volume();
    for (sxl::Lfo *l : {&l1_, &l2_}) { l->pos = 0.0; l->seed = 1u; l->out = 0.f; }
    snapLfos_ = true;
    wheel_ = pressure_ = 0.f;
    loaded_ = true;  // a project may have moved Load/Save: that isn't a press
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
    cycle_ = clamp((int)std::lround(get(kCycle)), 20, 2000);
    linked_ = akaizer::linkedFrequency(cycle_);
    knobStretch_ = std::lround(get(kStretch));
    semis_ = getInt(kPitch) + get(kFine) * 0.01;
    const float volTo = volume(), volStep = (volTo - vol_) / (float)std::max(1, ctx.numFrames);

    readMod();
    const bool song = ctx.transport.valid && ctx.transport.playing && ctx.transport.ppqValid;
    int ev = 0;
    for (int i = 0; i < ctx.numFrames; ++i) {
      if (++sinceMod_ >= kEvery) {
        sinceMod_ = 0;
        moveLfos(song ? std::max(0.0, ctx.transport.ppqPos + i * bpm_ / 60.0 / kRate) : -1.0);
        for (Voice &v : v_) if (v.on) modulate(v, false);
      }
      while (ev < ctx.numMidiEvents && ctx.midi[ev].sampleOffset <= i) midi(ctx.midi[ev++]);
      float l = 0, r = 0;
      for (Voice &v : v_) {
        if (!v.on) continue;
        const double pct = clamp((v.fitBeats > 0 ? v.fitBeats * 60.0 / bpm_ * kRate / (double)v.window * 100.0 : knobStretch_) * v.stretch, 25.0, 2000.0);
        const double st = clamp(semis_ + v.keySemis + v.bend, -36.0, 36.0);
        if (st != v.semis) { v.semis = st; v.rate = std::exp2(st / 12.0); }
        const int cycle = v.cycle == 1.f ? cycle_ : clamp((int)std::lround((float)cycle_ * v.cycle), 20, 2000);
        float a, b;
        if (v.engine == kAkaizer) {
          akaizer::Settings s;
          s.stretchPercent = pct;
          s.cycleLength = cycle;
          s.cycleFrequency = cycle == cycle_ ? linked_ : akaizer::linkedFrequency(cycle);
          int16_t x, y;
          v.old.next(s, st, kRate, v.loop, x, y);
          a = (float)x * (1.f / 32768.f);
          b = (float)y * (1.f / 32768.f);
        } else {
          v.live.next(cycle, pct * 0.01, v.rate, kRate, v.frames, false, v.loop, a, b);
        }
        v.fade = std::min(1.f, v.fade + v.fadeStep);
        filter(v, a, b);
        v.level += v.levelStep;
        const float g = v.gain * v.fade * v.level;
        l += a * g;
        r += b * g;
        if (!v.sounding()) { finish(v); v.key = -1; }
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
      case kLfoCut: case kEnvCut: std::snprintf(b, sizeof(b), n > 0 ? "+%d%%" : "%d%%", n); break;
      case kESustain: case kReso: case kL1Phase: case kL2Phase: std::snprintf(b, sizeof(b), "%d%%", n); break;
      case kEAttack: case kEDecay: case kERelease: case kFadeIn:
        if (n < 1000) std::snprintf(b, sizeof(b), "%d ms", n);
        else std::snprintf(b, sizeof(b), "%.1f s", (double)v * 0.001);
        break;
      case kCutoff:
        if (v < 1000.f) std::snprintf(b, sizeof(b), "%d Hz", n);
        else std::snprintf(b, sizeof(b), "%.1f k", (double)v * 0.001);
        break;
      case kL1Rate: case kL2Rate:
        if (sxl::inBeats(getInt(index + 1))) { out = sxl::kDivs[sxl::divOf(v)].name; return true; }
        std::snprintf(b, sizeof(b), sxl::hzOf(v) < 1.f ? "%.2f Hz" : (sxl::hzOf(v) < 10.f ? "%.1f Hz" : "%.0f Hz"), (double)sxl::hzOf(v));
        break;
      case kMySlot: out = slotText(clamp(n, 1, presets::kSlots) - 1); return true;
      case kMyStore: {
        const int s = say_;
        if (s && s >> 4 == n && getInt(kMyStore) == n) { out = (s & 15) == 1 ? (n == 0 ? "LOADED" : "SAVED") : ((s & 15) == 2 ? "EMPTY" : "FAILED"); return true; }
        return false;
      }
      case kPlace: out = browser_.placeText(); return true;
      case kFolder: out = browser_.folderText(); return true;
      case kSample: out = browser_.sampleText(); return true;
      default:
        if (index >= kSlot0 && index < kMySlot && (index - kSlot0) % 3 == 2) { std::snprintf(b, sizeof(b), n > 0 ? "+%d%%" : "%d%%", n); break; }
        return false;
    }
    out = b;
    return true;
  }

 private:
  struct Voice {
    akaizer::StretchVoice<int16_t> live;
    akaizer::LiveStretch old;
    akaizer::Capture view;
    int engine = kAkaizer;       // as it was when the note began
    bool sounding() const { return engine == kAkaizer ? old.sounding() : live.sounding(); }
    bool playing() const { return engine == kAkaizer ? old.playing() : live.playing(); }
    int key = -1, held = -1;
    bool on = false, loop = false;
    float gain = 1.f, fade = 1.f, fadeStep = 1.f;
    double keySemis = 0;
    float fitBeats = 0;
    long long window = 1, frames = 0;
    double semis = 0, rate = 1;
    browse::Loaded *from = nullptr;
    uint32_t age = 0;
    // modulation
    float vel = 1.f, note = 0.f, random = 0.f;
    int stage = 0, looped = 0;   // the envelope: 0 attack, 1 decay, 2 released
    float env = 0.f;
    float stretch = 1.f, cycle = 1.f, bend = 0.f, level = 1.f, levelStep = 0.f;
    float wet = 0.f;             // how much of the filter: glides, so it never clicks in
    mpc::dsp::SVF f1[2], f2[2];
  };
  struct Slot { int src = 0, dst = 0; float amt = 0.f; };

  // ---- modulation ----
  void readMod() {
    auto read = [&](sxl::Lfo &l, int shape, int phase) {
      l.shape = getInt(shape); l.rate = get(shape + 1); l.run = getInt(shape + 2); l.phase = get(phase) * 0.01f;
    };
    read(l1_, kL1Shape, kL1Phase);
    read(l2_, kL2Shape, kL2Phase);
    fadeMs_ = get(kFadeIn);
    filter_ = getInt(kFilter);
    cutTo_ = std::log2(get(kCutoff));
    reso_ = get(kReso) * 0.01f;
    lfoCut_ = get(kLfoCut) * 0.01f;
    envCut_ = get(kEnvCut) * 0.01f;
    bool wanted = lfoCut_ != 0.f || envCut_ != 0.f;
    any_ = false;
    for (int i = 0; i < kSlots; ++i) {
      Slot &s = slot_[i];
      s.src = getInt(kSlot0 + i * 3); s.dst = getInt(kSlot0 + i * 3 + 1); s.amt = get(kSlot0 + i * 3 + 2) * 0.01f;
      if (s.src == kSrcOff || s.dst == kDstOff) s.amt = 0.f;
      if (s.amt == 0.f) continue;
      any_ = true;
      if (s.dst == kDstCutoff || s.dst == kDstReso) wanted = true;
    }
    if (wanted && filter_ == kFiltOff) filter_ = kLP24;
    // a low-pass that is wide open does nothing: leave the sound exactly alone
    if (!wanted && (filter_ == kLP24 || filter_ == kLP12) && get(kCutoff) > 17900.f && reso_ == 0.f) filter_ = kFiltOff;
    const int beats = sxl::inBeats(l1_.run) | sxl::inBeats(l2_.run) << 1;
    if (beats != beats_) { beats_ = beats; requestDisplayUpdate(); }  // Rate reads in beats or Hz
  }
  void moveLfos(double songBeats) {
    float r1 = 1.f, r2 = 1.f;
    if (any_)
      for (const Slot &s : slot_) {
        if (s.amt == 0.f || (s.dst != kDstL1Rate && s.dst != kDstL2Rate)) continue;
        (s.dst == kDstL1Rate ? r1 : r2) *= std::exp2(3.f * s.amt * source(s.src, newest()));
      }
    l1_.advance(kEvery, kRate, bpm_, songBeats, r1, snapLfos_);
    l2_.advance(kEvery, kRate, bpm_, songBeats, r2, snapLfos_);
    snapLfos_ = false;
    fadeIn_ = fadeMs_ < 1.f ? 1.f : std::min(1.f, fadeIn_ + kEvery / (fadeMs_ * 0.001f * (float)kRate));
    cut_ += (cutTo_ - cut_) * 0.06f;  // 6 ms
  }
  const Voice &newest() const { const Voice *n = &v_[0]; for (const Voice &v : v_) if (v.age > n->age) n = &v; return *n; }
  float source(int s, const Voice &v) const {
    switch (s) {
      case kSrcL1: return l1_.out * fadeIn_;
      case kSrcL2: return l2_.out * fadeIn_;
      case kSrcEnv: return v.env;
      case kSrcVel: return v.vel;
      case kSrcKey: return v.note;
      case kSrcWheel: return wheel_;
      case kSrcPress: return pressure_;
      case kSrcRandom: return v.random;
      default: return 0.f;
    }
  }
  static bool oneSided(int s) { return s == kSrcEnv || s == kSrcVel || s == kSrcWheel || s == kSrcPress; }

  void moveEnv(Voice &v) {
    const float ms = kEvery * 1000.f / (float)kRate;
    auto k = [&](int p) { return std::exp(-ms / get(p)); };
    if (v.stage == 0) {
      const float a = get(kEAttack);
      v.env = a < 1.f ? 1.f : std::min(1.f, v.env + ms / a);
      if (v.env >= 1.f) { v.stage = 1; v.looped = 0; }
    } else if (v.stage == 1) {
      const float s = get(kESustain) * 0.01f;
      v.env = s + (v.env - s) * k(kEDecay);
      if (getBool(kELoop) && (v.looped += kEvery) > get(kEDecay) * 0.001f * (float)kRate * 3.f) v.stage = 0;
    } else {
      v.env *= k(kERelease);
    }
  }
  void modulate(Voice &v, bool first) {
    if (!first) moveEnv(v);
    float cut = cut_;
    // QUICK: the LFO and the envelope close the filter from where Cutoff is, so
    // they are heard even with it wide open.
    if (lfoCut_ != 0.f) cut += 2.5f * (lfoCut_ * l1_.out * fadeIn_ - std::fabs(lfoCut_) * fadeIn_);
    if (envCut_ != 0.f) cut += 5.f * (envCut_ > 0.f ? envCut_ * (v.env - 1.f) : envCut_ * v.env);
    float reso = reso_, st = 0.f, cy = 0.f, bend = 0.f, vol = 1.f;
    if (any_)
      for (const Slot &s : slot_) {
        if (s.amt == 0.f) continue;
        const float x = source(s.src, v), m = s.amt * x;
        switch (s.dst) {
          case kDstCutoff: cut += 5.f * m; break;                            // octaves
          case kDstReso: reso += m; break;
          case kDstPitch: bend += 24.f * s.amt * std::fabs(s.amt) * x; break;  // fine near 0
          case kDstStretch: st += 2.f * m; break;                            // 4x or a quarter, at most
          case kDstCycle: cy += 3.f * m; break;
          case kDstVolume: {  // turns down only: tremolo, gates
            const float u = oneSided(s.src) ? x : 0.5f + 0.5f * x, a = std::fabs(s.amt);
            vol *= clamp(1.f - a * (s.amt > 0.f ? 1.f - u : u), 0.f, 1.f);
            break;
          }
          default: break;
        }
      }
    v.stretch = st == 0.f ? 1.f : std::exp2(st);
    v.cycle = cy == 0.f ? 1.f : std::exp2(cy);
    v.bend = bend;
    if (first) v.level = vol;
    v.levelStep = (vol - v.level) * (1.f / kEvery);
    if (filter_ != kFiltOff || v.wet > 0.f) {
      const float hz = clamp(std::exp2(cut), 20.f, 20000.f), q = clamp(reso, 0.f, 1.f) * 0.93f;
      for (int c = 0; c < 2; ++c) {
        v.f1[c].set(hz, kind_ == kLP24 ? q * 0.35f : q);
        if (kind_ == kLP24) v.f2[c].set(hz, q);
      }
    }
    if (filter_ != kFiltOff) kind_ = filter_;
    if (first) v.wet = filter_ != kFiltOff ? 1.f : 0.f;
  }
  void filter(Voice &v, float &l, float &r) {
    if (filter_ == kFiltOff && v.wet <= 0.f) return;
    v.wet = clamp(v.wet + (filter_ != kFiltOff ? 0.005f : -0.005f), 0.f, 1.f);
    float *x[2] = {&l, &r};
    for (int c = 0; c < 2; ++c) {
      float lp, bp, hp;
      v.f1[c].processAll(*x[c], lp, bp, hp);
      const float y = kind_ == kLP12 ? lp : (kind_ == kBand ? bp * 1.4f : (kind_ == kHigh ? hp : v.f2[c].process(lp, mpc::dsp::SVF::Mode::Lowpass)));
      *x[c] += v.wet * (y - *x[c]);
    }
  }

  // ---- the user's presets: on the browser's thread ----
  static bool inPreset(int i) { return (i < kPlace || i > kSample) && (i < kMySlot || i > kMyName); }
  void myPresets() {
    const std::string dir = browser_.dataFolder();
    if (--namesIn_ < 0) {  // now and then: another Stretch Sampler may have saved one
      namesIn_ = 130;
      for (int i = 0; i < presets::kSlots; ++i) { presets::File f; const bool ok = presets::read(presets::path(dir, i), f); nameSlot(i, ok ? f.name : ""); }
    }
    if (loaded_.exchange(false)) { button_.forget(); say_ = 0; }
    const int slot = getInt(kMySlot) - 1, zone = getInt(kMyStore);
    if (slot != slotSeen_) { slotSeen_ = slot; tell(0); }
    if (say_ && zone != say_ >> 4) tell(0);
    const int what = button_.poll(zone, getNormalised(kMyStore), 1);
    if (what < 0) return;
    presets::File f;
    if (what == 0) {
      if (!presets::read(presets::path(dir, slot), f)) { tell(2 | zone << 4); return; }
      for (int i = 0; i < numParams(); ++i) {
        if (!inPreset(i)) continue;
        float v = param(i).def;
        for (const auto &x : f.values) if (x.first == param(i).id) v = x.second;
        set(i, v);
      }
      if (!f.sample.empty()) browser_.restore(f.sample);  // MISSING if it has gone; the settings stay
      tell(1 | zone << 4);
    } else {
      const int n = getInt(kMyName);
      f.name = n ? param(kMyName).choices[(size_t)n] : browse::shortName(browser_.sampleName()).substr(0, 9);
      if (f.name.empty()) f.name = "Mine";
      f.sample = browser_.saved();
      for (int i = 0; i < numParams(); ++i) if (inPreset(i)) f.values.push_back({param(i).id, get(i)});
      const bool ok = presets::write(presets::path(dir, slot), f);
      if (ok) nameSlot(slot, f.name);
      tell((ok ? 1 : 3) | zone << 4);
    }
  }
  void tell(int what) { if (say_.exchange(what) != what) browser_.redraw(); }
  void nameSlot(int i, const std::string &n) {
    std::lock_guard<std::mutex> g(names_);
    if (name_[(size_t)i] != n) { name_[(size_t)i] = n; browser_.redraw(); }
  }
  std::string slotText(int i) {
    std::lock_guard<std::mutex> g(names_);
    return std::to_string(i + 1) + " " + (name_[(size_t)i].empty() ? "Empty" : name_[(size_t)i]);
  }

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
    const Voice *last = nullptr;  // the note it takes over from, if one is held
    for (const Voice &v : v_) if (v.on && v.stage != 2 && (!last || v.age > last->age)) last = &v;
    int held = 0;
    Voice *pick = nullptr, *old = nullptr;
    for (Voice &v : v_) {
      if (!v.on) { if (!pick) pick = &v; continue; }
      if (v.playing()) { ++held; if (!old || v.age < old->age) old = &v; }
    }
    if (held >= kPoly && old) stop(*old);
    if (!pick) { pick = &v_[0]; for (Voice &v : v_) if (v.age < pick->age) pick = &v; }

    Voice &v = *pick;
    v.live.reset();
    v.old.reset();
    finish(v);
    v.engine = getInt(kEngine);
    v.from = smp;
    smp->users.fetch_add(1, std::memory_order_acq_rel);
    v.frames = total - a;  // grains read past End and fade out, so End never clicks
    v.window = b - a;
    v.key = v.held = key;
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

    // modulation starts with the note
    v.vel = (float)vel * (1.f / 127.f);
    v.note = clamp((float)(key - 60) * (1.f / 24.f), -2.f, 2.f);
    v.random = sxl::noise(clock_, 99u);
    if (last && getInt(kETrig) == 1) { v.env = last->env; v.stage = last->stage; v.looped = last->looped; }  // First: it carries on
    else { v.env = get(kEAttack) < 1.f ? 1.f : 0.f; v.stage = v.env >= 1.f ? 1 : 0; v.looped = 0; }
    bool restarted = false;
    for (sxl::Lfo *l : {&l1_, &l2_}) if (sxl::perNote(l->run)) { l->restart(); restarted = true; }
    fadeIn_ = fadeMs_ < 1.f ? 1.f : 0.f;
    if (restarted && !last) snapLfos_ = true;  // nothing else sounds: right on the shape
    sinceMod_ = kEvery;  // and at once
    for (int c = 0; c < 2; ++c) { v.f1[c].reset(); v.f2[c].reset(); }
    modulate(v, true);
    if (any_) {
      float m = 0.f;
      for (const Slot &s : slot_) if (s.dst == kDstStart) m += s.amt * source(s.src, v);
      const long long to = clamp(a + (long long)(m * (float)total), 0LL, std::max(0LL, total - 64));
      if (m != 0.f) { a = to; v.window = std::max(64LL, b - a); v.frames = total - a; }
    }
    if (v.engine == kAkaizer) {
      v.view.view = smp->data.data() + a * 2;
      v.view.frames = v.frames;
      v.view.window = v.window;
      v.view.recording = false;
      v.old.start(&v.view);
      v.old.setEnd(v.window);
    } else {
      v.live.start(smp->data.data() + a * 2, v.window);
    }
  }

  void finish(Voice &v) {
    v.on = false;
    if (v.from) v.from->users.fetch_sub(1, std::memory_order_acq_rel);
    v.from = nullptr;
  }
  void stop(Voice &v) { v.live.stop(); v.old.stop(); v.key = -1; v.loop = false; }

  void midi(const MidiEvent &e) {
    if (e.isNoteOn()) noteOn(e.note(), e.velocity());
    else if (e.isAftertouch() || e.status() == 0xA0) pressure_ = (float)e.data[e.isAftertouch() ? 1 : 2] * (1.f / 127.f);
    else if (e.isController() && e.controller() == 1) wheel_ = (float)e.controllerValue() * (1.f / 127.f);
    else if (e.isNoteOff()) {
      for (Voice &v : v_) if (v.on && v.held == e.note()) { v.stage = 2; v.held = -1; }
      if (getInt(kPlay) != kOneShot) for (Voice &v : v_) if (v.on && v.key == e.note()) stop(v);
      for (Voice &v : v_) if (v.on && v.loop && v.key == e.note()) stop(v);  // (Play changed while held)
    } else if (e.isAllNotesOff()) {
      for (Voice &v : v_) if (v.on) stop(v);
    }
  }

  static constexpr int kPoly = 4;
  std::array<Voice, 8> v_;  // 4 playing, the rest fading out
  int cycle_ = 800, linked_ = 51;
  double knobStretch_ = 200, semis_ = 0, bpm_ = 120;
  float vol_ = 0.9f;
  uint32_t clock_ = 0;

  Slot slot_[kSlots];
  sxl::Lfo l1_, l2_;
  bool any_ = false, snapLfos_ = true;
  int filter_ = kFiltOff, kind_ = kLP24, sinceMod_ = kEvery, beats_ = -1;
  float lfoCut_ = 0.f, envCut_ = 0.f;
  float cut_ = 14.1f, cutTo_ = 14.1f, reso_ = 0.f, fadeMs_ = 0.f, fadeIn_ = 1.f, wheel_ = 0.f, pressure_ = 0.f;

  presets::RestButton button_;
  int slotSeen_ = -1, namesIn_ = 0;
  std::atomic<int> say_{0};  // 1 done, 2 empty, 3 failed; and the choice it is about << 4
  std::atomic<bool> loaded_{false};
  std::mutex names_;
  std::array<std::string, presets::kSlots> name_;
  browse::Browser browser_;  // last: its thread stops before anything it uses goes
};

MPC_PLUGIN_ENTRY(StretchSampler)
