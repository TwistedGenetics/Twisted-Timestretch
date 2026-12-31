// Stretch Sampler for the Akai MPC Sample (MPC SXL): the Mac plug-in's stretch
// engine as an instrument. It loads WAVs from the card (data/Samples) and
// stretches the whole sample as it plays, so Stretch, Cycle and Pitch can be
// turned while a note sounds.
//
// Parameters are in screen order, three to a page (K1 K2 K3). Ids, order and
// the uid are permanent once projects use them: append new ones at the end.

#include "mpc_plugin.h"
#include "dsp/wav.h"

#include "../../../Source/Engine/AkaizerLive.h"

#include <algorithm>
#include <array>
#include <memory>
#include <thread>

#include <dirent.h>
#include <stdlib.h>
#include <sys/stat.h>

using namespace mpc;

namespace {
enum Params {
  kStretch, kCycle, kPitch,     // STRETCH
  kSample, kStart, kEnd,        // SAMPLE
  kPlay, kVoicing, kFit,        // PLAY
  kKeyTrack, kRoot, kFine,      // KEYS
  kAttack, kVelocity, kVolume,  // LEVEL
  kNumParams
};
enum { kOneShot, kGate, kLoop };
constexpr double kRate = 44100.0;  // the MPC's fixed rate
constexpr int kMaxFiles = 64;
constexpr size_t kMaxWords = 32u * 1024 * 1024;  // 64 MB: about 6 minutes of stereo
constexpr float kFitBeats[] = {0, 1, 2, 4, 8, 16, 32};

std::string dirOf(const std::string &p) {
  const size_t s = p.find_last_of('/');
  return s == std::string::npos ? "." : p.substr(0, s);
}

// SXL runs the plugin from a folder in RAM where each file is a link to the
// card. README.txt's link leads to the real folder, so files added to the card
// are found too.
std::string sampleFolder() {
  const std::string lib = mpc::detail::libraryPath();
  std::string base = dirOf(lib);
  struct stat st;
  if (stat((base + "/data/Samples").c_str(), &st) != 0) base = dirOf(base);  // (VST/ in Akai's layout)
  std::string dir = base + "/data/Samples";
  if (char *real = realpath((dir + "/README.txt").c_str(), nullptr)) {
    dir = dirOf(real);
    free(real);
  }
  return dir;
}

struct Sample {
  std::string file, name;
  std::vector<int16_t> data;  // interleaved stereo
  std::atomic<int> state{0};  // 0 loading, 1 ready, 2 unusable
};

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
    i.version = 100;
    i.isInstrument = true;
    i.numInputs = 0;
    i.numOutputs = 2;
    return i;
  }

  StretchSampler() : Plugin(makeInfo()) {
    scan();
    // Stretch is parameter 0, which the host nudges on every load: it is only
    // read inside process(), so that is silent. Units are part of the value text.
    addParam(logParam("stretch", "Stretch", 25, 2000, 200, "", 0));
    addParam(logParam("cycle", "Cycle", 20, 2000, 800, "", 0));
    addParam(intParam("pitch", "Pitch", -24, 24, 0));
    addParam(intParam("sample", "Sample", 0, std::max(1, numFiles_ - 1), 0));
    addParam(floatParam("start", "Start", 0, 100, 0, "", 0));
    addParam(floatParam("end", "End", 0, 100, 100, "", 0));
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
    loader_ = std::thread([this] { loadAll(); });
  }
  ~StretchSampler() override {
    quit_ = true;
    if (loader_.joinable()) loader_.join();
  }

  void reset() override {
    for (Voice &v : v_) { v.live.reset(); v.key = -1; v.on = false; }
    vol_ = volume();
  }

  // The project remembers the sample by its file name, so adding files to the
  // folder doesn't change what a project plays.
  void saveExtraState(std::vector<uint8_t> &out) override {
    const int i = getInt(kSample);
    if (i < numFiles_) out.assign(files_[i].file.begin(), files_[i].file.end());
  }
  void loadExtraState(const uint8_t *d, size_t n) override {
    const std::string want((const char *)d, n);
    for (int i = 0; i < numFiles_; ++i) if (files_[i].file == want) { set(kSample, (float)i); return; }
  }

  void process(ProcessContext &ctx) override {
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
        if (!v.live.sounding()) { v.on = false; v.key = -1; }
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
      case kSample:
        if (n >= numFiles_) std::snprintf(b, sizeof(b), numFiles_ ? "-" : "NO WAVS");
        else std::snprintf(b, sizeof(b), "%s", files_[n].state == 2 ? "CAN'T LOAD" : files_[n].name.c_str());
        break;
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
    uint32_t age = 0;
  };

  float volume() const { const float x = get(kVolume) * 0.01f; return x * x * 1.6f; }

  void noteOn(int key, int vel) {
    const int si = getInt(kSample);
    if (si >= numFiles_ || files_[si].state != 1) return;
    const Sample &smp = files_[si];
    const auto total = (long long)(smp.data.size() / 2);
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
    akaizer::Capture &c = v.view[0];
    c.view = smp.data.data() + a * 2;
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

  void scan() {
    dir_ = sampleFolder();
    std::vector<std::string> f;
    if (DIR *d = opendir(dir_.c_str())) {
      while (const dirent *e = readdir(d)) {
        std::string n = e->d_name;
        if (n.size() < 5 || n[0] == '.') continue;
        std::string x = n.substr(n.size() - 4);
        std::transform(x.begin(), x.end(), x.begin(), [](unsigned char c) { return (char)std::tolower(c); });
        if (x == ".wav") f.push_back(n);
      }
      closedir(d);
    }
    std::sort(f.begin(), f.end());
    numFiles_ = std::min((int)f.size(), kMaxFiles);
    for (int i = 0; i < numFiles_; ++i) {
      files_[i].file = f[(size_t)i];
      std::string n = f[(size_t)i].substr(0, f[(size_t)i].size() - 4);
      if (n.size() > 11) n = n.substr(0, 7) + ".." + n.substr(n.size() - 2);  // "Think B..74"
      files_[i].name = n;
    }
  }

  // On its own thread: the plugin opens at once and samples appear as they load.
  void loadAll() {
    size_t used = 0;
    for (int i = 0; i < numFiles_ && !quit_; ++i) {
      Sample &s = files_[i];
      const std::string path = dir_ + "/" + s.file;
      struct stat st;
      dsp::WavData w;
      if (stat(path.c_str(), &st) != 0 || (size_t)st.st_size > kMaxWords * 4 || !dsp::loadWav(path, w)) { s.state = 2; continue; }
      const size_t n = w.numFrames();
      std::vector<int16_t> d(n * 2);
      const std::vector<float> &L = w.channels[0], &R = w.channels[w.numChannels() > 1 ? 1 : 0];
      auto word = [](float x) { return (int16_t)std::lrintf(std::max(-32768.f, std::min(32767.f, x * 32768.f))); };
      for (size_t k = 0; k < n; ++k) { d[k * 2] = word(L[k]); d[k * 2 + 1] = word(R[k]); }
      if (std::fabs(w.sampleRate - kRate) > 1.0)
        d = akaizer::repitch(d.data(), d.size(), 2, 12.0 * std::log2(w.sampleRate / kRate));
      if (d.size() < 256 || used + d.size() > kMaxWords) { s.state = 2; continue; }
      used += d.size();
      s.data = std::move(d);
      s.state = 1;
    }
  }

  static constexpr int kPoly = 4;
  std::array<Voice, 8> v_;  // 4 playing, the rest fading out
  std::array<Sample, kMaxFiles> files_;
  int numFiles_ = 0;
  std::string dir_;
  std::thread loader_;
  std::atomic<bool> quit_{false};
  akaizer::Settings set_;
  double knobStretch_ = 200, semis_ = 0, bpm_ = 120;
  float vol_ = 0.9f;
  uint32_t clock_ = 0;
};

MPC_PLUGIN_ENTRY(StretchSampler)
