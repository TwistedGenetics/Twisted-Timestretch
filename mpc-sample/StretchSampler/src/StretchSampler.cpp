// Stretch Sampler for the Akai MPC Sample (MPC SXL): Choppage's live Akai
// stretch (Source/Engine/AkaiGrains.h) as an instrument. It plays WAVs from anywhere on the card (browser.h)
// and stretches the whole sample as it plays, so Stretch, Cycle and Pitch can be
// turned while a note sounds. A filter with an LFO and a decay envelope, and a
// second LFO for Stretch, Cycle and Pitch: left alone they are skipped and the sound is exactly the bare stretch.
//
// Parameters are in screen order, three to a page (K1 K2 K3). Ids, order and
// the uid are permanent once projects use them: append new ones at the end.

#include "dsp/svf.h"
#include "browser.h"
#include "presets.h"
#include "recorder.h"
#include "../../shared/sxl_mod.h"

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
  // v0.6.0
  kFilter, kCutoff, kReso,      // FILTER
  kL1Shape, kL1Rate, kL1Run,    // LFO
  kLfoCut, kEnvCut, kEDecay,    // LFO 1 AMT
  // v0.7.0
  kL2Shape, kL2Rate, kL2Run,    // LFO 2
  kL2Str, kL2Cyc, kL2Pit,       // LFO 2 AMT
  kMySlot, kMyStore, kMyName,   // MY PRESETS (v0.8.0)
  kRecLength, kRecord, kThen,   // RESAMPLE (v0.9.0)
  kNumParams
};
enum { kOneShot, kGate, kLoop };
enum { kLP24, kLP12, kBand, kHigh };
constexpr int kEvery = 8;      // the LFOs, envelope and filter move every 8 samples
constexpr float kRound = 0.06f;  // twice over, 3 ms each: sharp LFO edges and restarts don't click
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
    i.version = 900;
    i.isInstrument = true;
    i.numInputs = 0;
    i.numOutputs = 2;
    return i;
  }

  StretchSampler()
      : Plugin(makeInfo()),
        browser_([this](int k) { return getNormalised(kPlace + k); },
                 [this](int k, float v) { setNormalised(kPlace + k, v); }, [this] { return getBool(kReverse); },
                 [this] { myPresets(); record(); }) {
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
    addParam(choiceParam("filter", "Filter", {"LP 24", "LP 12", "BAND", "HIGH"}, kLP24));
    addParam(logParam("cutoff", "Cutoff", 40, 18000, 18000, "", 0));
    addParam(floatParam("reso", "Reso", 0, 100, 0, "", 0));
    addParam(choiceParam("l1shape", "Shape", {"SINE", "TRI", "SAW UP", "SAW DN", "SQUARE", "S+H", "RANDOM", "PLUCK"}, 0));
    addParam(floatParam("l1rate", "Rate", 0, 1, sxl::rateFor("1/4"), "", 3));
    addParam(choiceParam("l1run", "Run", {"FREE", "TRIG", "ONE SHOT", "SYNC", "SYNC TRG", "SYNC ONE"}, sxl::kSync));
    addParam(floatParam("lfocut", "LFO Amt", -100, 100, 0, "", 0));
    addParam(floatParam("envcut", "Env Amt", -100, 100, 0, "", 0));
    addParam(logParam("edecay", "Decay", 10, 8000, 400, "", 0));
    addParam(choiceParam("l2shape", "Shape 2", {"SINE", "TRI", "SAW UP", "SAW DN", "SQUARE", "S+H", "RANDOM", "PLUCK"}, 0));
    addParam(floatParam("l2rate", "Rate 2", 0, 1, sxl::rateFor("1 BAR"), "", 3));
    addParam(choiceParam("l2run", "Run 2", {"FREE", "TRIG", "ONE SHOT", "SYNC", "SYNC TRG", "SYNC ONE"}, sxl::kSync));
    addParam(floatParam("l2stretch", "Str Amt", -100, 100, 0, "", 0));
    addParam(floatParam("l2cycle", "Cyc Amt", -100, 100, 0, "", 0));
    addParam(floatParam("l2pitch", "Pit Amt", -100, 100, 0, "", 0));
    addParam(intParam("myslot", "Slot", 1, presets::kSlots, 1));
    addParam(choiceParam("mystore", "Action", {"LOAD", "-", "SAVE"}, 1));
    addParam(choiceParam("myname", "Name", {"AUTO", "Break", "Amen", "Think", "Kick", "Snare", "Hats", "Fill", "Vocal", "Ragga", "Bass", "Stab", "Pad",
                                            "FX", "Dark", "Weird", "Tune 1", "Tune 2", "Tune 3", "Tune 4"}, 0));
    addParam(choiceParam("reclen", "Length", {"NOTE", "1 BAR", "2 BARS", "4 BARS", "8 BARS"}, 2));
    addParam(choiceParam("record", "Record", {"-", "REC"}, 0));
    addParam(choiceParam("then", "Then", {"STAY", "LOAD IT"}, 0));
    lfo_.id = 1u; lfo2_.id = 2u;
    if (numParams() != kNumParams) mpc::log("StretchSampler: parameter count mismatch");
    browser_.begin();
  }
  ~StretchSampler() override {
    browser_.stop();
  }

  void reset() override {
    for (Voice &v : v_) { v.live.reset(); v.key = -1; finish(v); }
    vol_ = volume();
    for (sxl::Lfo *l : {&lfo_, &lfo2_}) { l->pos = 0.0; l->seed = l->id; l->out = 0.f; }
    wasSong_ = false;
  }

  // The project remembers the sample by where it is on the card, so adding
  // files doesn't change what a project plays.
  void saveExtraState(std::vector<uint8_t> &out) override {
    const std::string p = browser_.saved();
    out.assign(p.begin(), p.end());
  }
  void loadExtraState(const uint8_t *d, size_t n) override { loaded_ = true; browser_.restore(std::string((const char *)d, n)); }

  void process(ProcessContext &ctx) override {
    browser_.tick();
    if (browser_.takeChanged()) requestDisplayUpdate();
    if (ctx.transport.valid && ctx.transport.tempoValid && ctx.transport.bpm > 20) bpm_ = ctx.transport.bpm;
    cycle_ = clamp((int)std::lround(get(kCycle)), 20, 2000);
    knobStretch_ = std::lround(get(kStretch));
    semis_ = getInt(kPitch) + get(kFine) * 0.01;
    const float volTo = volume(), volStep = (volTo - vol_) / (float)std::max(1, ctx.numFrames);

    readMod();
    sway();
    const bool song = ctx.transport.valid && ctx.transport.playing && ctx.transport.ppqValid;
    // Our own beat clock, drawn to the song's: a song position that moves in steps doesn't shake the LFOs.
    if (song) {
      const double off = ctx.transport.ppqPos - beat_;
      beat_ = !wasSong_ || std::fabs(off) > 0.1 ? ctx.transport.ppqPos : beat_ + off * 0.02;
    }
    wasSong_ = song;
    int ev = 0;
    for (int i = 0; i < ctx.numFrames; ++i) {
      if (++since_ >= kEvery) {
        since_ = 0;
        beat_ += kEvery * bpm_ / 60.0 / kRate;
        const double at = song ? std::max(0.0, beat_) : -1.0;
        for (sxl::Lfo *l : {&lfo_, &lfo2_}) l->advance(kEvery, kRate, bpm_, at, 1.f, true);  // each note rounds it for itself
        sway();
        cut_ += (cutTo_ - cut_) * 0.03f;  // 6 ms
        for (Voice &v : v_) if (v.on) { v.env *= envStep_; move(v, false); }
      }
      while (ev < ctx.numMidiEvents && ctx.midi[ev].sampleOffset <= i) midi(ctx.midi[ev++]);
      float l = 0, r = 0;
      bool any = false;
      for (Voice &v : v_) {
        if (!v.on) continue;
        any = true;
        double pct = v.fitBeats > 0
            ? std::min(2000.0, std::max(25.0, v.fitBeats * 60.0 / bpm_ * kRate / (double)v.window * 100.0)) : knobStretch_;
        if (swayStretch_ != 1.0) pct = clamp(pct * swayStretch_, 25.0, 2000.0);
        const double st = clamp(semis_ + v.keySemis + v.pitch2, -36.0, 36.0);
        if (st != v.semis) { v.semis = st; v.rate = std::exp2(st / 12.0); }
        float a, b;
        v.live.next(swayCycle_, pct * 0.01, v.rate, kRate, v.frames, false, v.loop, a, b);
        v.fade = std::min(1.f, v.fade + v.fadeStep);
        if (filter_ || v.wet > 0.f) filter(v, a, b);
        float g = v.gain * v.fade;
        const bool over = !v.live.sounding();
        if (over && v.wet > 0.f) g *= v.tail = std::max(0.f, v.tail - 1.f / 700.f);  // the filter rings on for 16 ms
        l += a * g;
        r += b * g;
        if (over && (v.wet <= 0.f || v.tail <= 0.f)) { finish(v); v.key = -1; }
      }
      vol_ += volStep;
      ctx.outputs[0][i] = limit(l * vol_);
      ctx.outputs[1][i] = limit(r * vol_);
      rec_.write(ctx.outputs[0][i], ctx.outputs[1][i], any);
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
      case kReso: std::snprintf(b, sizeof(b), "%d%%", n); break;
      case kLfoCut: case kEnvCut: case kL2Str: case kL2Cyc: case kL2Pit: std::snprintf(b, sizeof(b), n > 0 ? "+%d%%" : "%d%%", n); break;
      case kEDecay:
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
      case kRecord: {
        const int s = recSay_;
        if (s == 1) out = "ARMED";
        else if (s == 2) { std::snprintf(b, sizeof(b), "%d s", (int)rec_.seconds()); out = b; }
        else if (s == 3) out = "FAILED";
        else if (s > 3) { std::snprintf(b, sizeof(b), "R%02d OK", s - 3); out = b; }
        else return false;
        return true;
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
    akaizer::StretchVoice<int16_t> live;
    int key = -1;
    bool on = false, loop = false;
    float gain = 1.f, fade = 1.f, fadeStep = 1.f;
    double keySemis = 0;
    float fitBeats = 0;
    long long window = 1, frames = 0;
    double semis = 0, rate = 1;
    browse::Loaded *from = nullptr;
    uint32_t age = 0;
    float cut1 = 14.f, cut2 = 14.f, pitch1 = 0.f, pitch2 = 0.f;
    float tail = 1.f;
    float env = 0.f, wet = 0.f;  // wet: how much of the filter, glides so it never clicks in
    mpc::dsp::SVF f1[2], f2[2];
  };

  void readMod() {
    lfo_.shape = getInt(kL1Shape); lfo_.rate = get(kL1Rate); lfo_.run = getInt(kL1Run);
    lfo2_.shape = getInt(kL2Shape); lfo2_.rate = get(kL2Rate); lfo2_.run = getInt(kL2Run);
    strAmt_ = get(kL2Str) * 0.01f; cycAmt_ = get(kL2Cyc) * 0.01f; pitAmt_ = get(kL2Pit) * 0.01f;
    cutTo_ = std::log2(get(kCutoff));
    reso_ = get(kReso) * 0.0093f;
    lfoCut_ = get(kLfoCut) * 0.01f;
    envCut_ = get(kEnvCut) * 0.01f;
    envStep_ = std::exp(-kEvery * 1000.f / ((float)kRate * get(kEDecay)));
    kind_ = getInt(kFilter);
    // a low-pass that is wide open and that nothing moves does nothing: leave the sound exactly alone
    filter_ = kind_ > kLP12 || get(kCutoff) < 17900.f || reso_ > 0.f || lfoCut_ != 0.f || envCut_ != 0.f;
    const int beats = sxl::inBeats(lfo_.run) | sxl::inBeats(lfo2_.run) << 1;
    if (beats != beats_) { if (beats_ >= 0) requestDisplayUpdate(); beats_ = beats; }  // Rate reads in beats or Hz
  }
  // LFO 2: Stretch up to 4x and a quarter, Cycle up to 8x and an eighth, Pitch an octave (fine near 0).
  void sway() {
    const float x = lfo2_.out;
    swayStretch_ = strAmt_ == 0.f ? 1.0 : (double)std::exp2(2.f * strAmt_ * x);
    swayCycle_ = cycAmt_ == 0.f ? cycle_ : clamp((int)std::lround((float)cycle_ * std::exp2(3.f * cycAmt_ * x)), 20, 2000);
    swayPitch_ = 12.f * pitAmt_ * std::fabs(pitAmt_) * x;
  }
  // The LFO and the envelope close the filter from where Cutoff is, so they are heard even with it wide open.
  void move(Voice &v, bool first) {
    v.pitch1 = first ? swayPitch_ : v.pitch1 + (swayPitch_ - v.pitch1) * kRound;
    v.pitch2 = first || std::fabs(v.pitch1 - v.pitch2) < 1e-5f ? v.pitch1 : v.pitch2 + (v.pitch1 - v.pitch2) * kRound;
    if (swayPitch_ == 0.f && std::fabs(v.pitch1) < 1e-4f) v.pitch1 = v.pitch2 = 0.f;
    float cut = cut_ + 2.5f * (lfoCut_ * lfo_.out - std::fabs(lfoCut_));
    cut += 5.f * (envCut_ > 0.f ? envCut_ * (v.env - 1.f) : envCut_ * v.env);
    v.cut1 = first ? cut : v.cut1 + (cut - v.cut1) * kRound;
    v.cut2 = first ? cut : v.cut2 + (v.cut1 - v.cut2) * kRound;
    if (!filter_ && v.wet <= 0.f) return;
    const float hz = clamp(std::exp2(v.cut2), 20.f, 20000.f);
    for (int c = 0; c < 2; ++c) {
      v.f1[c].set(hz, kind_ == kLP24 ? reso_ * 0.35f : reso_);
      if (kind_ == kLP24) v.f2[c].set(hz, reso_);
    }
  }
  void filter(Voice &v, float &l, float &r) {
    v.wet = clamp(v.wet + (filter_ ? 0.003f : -0.003f), 0.f, 1.f);
    float *x[2] = {&l, &r};
    for (int c = 0; c < 2; ++c) {
      float lp, bp, hp;
      v.f1[c].processAll(*x[c], lp, bp, hp);
      const float y = kind_ == kLP12 ? lp : (kind_ == kBand ? bp * 1.4f : (kind_ == kHigh ? hp : v.f2[c].process(lp, mpc::dsp::SVF::Mode::Lowpass)));
      *x[c] += v.wet * (y - *x[c]);
    }
  }

  // ---- resampling: on the browser's thread ----
  void record() {
    using R = resample::Recorder;
    const int zone = getInt(kRecord), fired = recButton_.poll(zone, getNormalised(kRecord), 0);
    const bool moved = zone != recZone_;
    recZone_ = zone;
    if (moved) { if (zone == 0) rec_.stop(); recSay(0); }
    if (fired == 1) {
      static const int bars[] = {0, 1, 2, 4, 8};
      if (rec_.arm(bars[getInt(kRecLength)])) recSay(1);
    }
    const int st = rec_.state();
    if (st == R::kRolling) { recSay(2); const int s = (int)rec_.seconds(); if (s != recSecond_) { recSecond_ = s; browser_.redraw(); } }
    if (st != R::kDone) return;
    const std::string folder = browser_.newFolder();
    const int n = browser_.nextNumber(folder);
    std::string name, as;  // the sample's name without its numbers, which would read as a tempo
    for (char c : browser_.sampleName()) if (!(c >= '0' && c <= '9') && !(c == ' ' && (name.empty() || name.back() == ' '))) name += c;
    name = name.substr(0, 20);
    while (!name.empty() && name.back() == ' ') name.pop_back();
    char num[16];
    std::snprintf(num, sizeof(num), "R%02d", n);
    as = folder + "/" + num + (name.empty() ? "" : " " + name) + (rec_.bars() ? " " + std::to_string((int)std::lround(rec_.bpm())) : "") + ".wav";
    const bool ok = rec_.save(as);
    recSay(ok ? 3 + n : 3);
    if (ok && getInt(kThen) == 1) browser_.open(as);
  }
  void recSay(int what) { if (recSay_.exchange(what) != what) browser_.redraw(); }

  // ---- the user's presets: on the browser's thread ----
  static bool inPreset(int i) { return (i < kPlace || i > kSample) && i < kMySlot; }
  void myPresets() {
    const std::string dir = browser_.dataFolder();
    if (--namesIn_ < 0) {  // now and then: another Stretch Sampler may have saved one
      namesIn_ = 130;
      for (int i = 0; i < presets::kSlots; ++i) { presets::File f; const bool ok = presets::read(presets::path(dir, i), f); nameSlot(i, ok ? f.name : ""); }
    }
    if (loaded_.exchange(false)) { button_.forget(); recButton_.forget(); say_ = 0; }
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
      f.name = n ? param(kMyName).choices[(size_t)n] : browse::shortName(browser_.sampleName(), 11);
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
    rec_.note(bpm_);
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
    v.frames = total - a;  // grains read past End and fade out, so End never clicks
    v.window = b - a;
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
    v.env = v.tail = 1.f;
    v.wet = filter_ ? 1.f : 0.f;
    for (sxl::Lfo *l : {&lfo_, &lfo2_}) if (sxl::perNote(l->run)) { l->restart(); l->advance(0, kRate, bpm_, -1.0, 1.f, true); }
    sway();
    for (int c = 0; c < 2; ++c) { v.f1[c].reset(); v.f2[c].reset(); }
    move(v, true);
    v.live.start(smp->data.data() + a * 2, v.window);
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
  int cycle_ = 800;
  double knobStretch_ = 200, semis_ = 0, bpm_ = 120;
  float vol_ = 0.9f;
  uint32_t clock_ = 0;
  sxl::Lfo lfo_, lfo2_;
  float strAmt_ = 0.f, cycAmt_ = 0.f, pitAmt_ = 0.f;
  double swayStretch_ = 1.0, beat_ = 0.0;
  float swayPitch_ = 0.f;
  int swayCycle_ = 800;
  bool filter_ = false, wasSong_ = false;
  int kind_ = kLP24, since_ = kEvery, beats_ = -1;
  float cut_ = 14.1f, cutTo_ = 14.1f, reso_ = 0.f, lfoCut_ = 0.f, envCut_ = 0.f, envStep_ = 1.f;
  presets::RestButton button_, recButton_;
  resample::Recorder rec_;
  std::atomic<int> recSay_{0};  // 1 armed, 2 rolling, 3 failed, 3 + n saved as number n
  int recZone_ = 0, recSecond_ = -1;
  int slotSeen_ = -1, namesIn_ = 0;
  std::atomic<int> say_{0};  // 1 done, 2 empty, 3 failed; and the choice it is about << 4
  std::atomic<bool> loaded_{false};
  std::mutex names_;
  std::array<std::string, presets::kSlots> name_;
  browse::Browser browser_;  // last: its thread stops before anything it uses goes
};

MPC_PLUGIN_ENTRY(StretchSampler)
