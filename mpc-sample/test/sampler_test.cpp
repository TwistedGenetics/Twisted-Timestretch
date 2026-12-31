// Tests the Stretch Sampler through its VST2 entry point, from a folder laid out as
// SXL lays it out.  ./sampler_test <plugin .so> <Test Break 174.wav> [outdir] [card folder]

#include <dlfcn.h>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <string>
#include <vector>
#include <unistd.h>

#include "mpc_vst2_abi.h"

static const float SR = 44100.f;
static int g_fail = 0, g_pass = 0;
#define CHECK(ok, ...) do { if (ok) ++g_pass; else { ++g_fail; if (g_fail < 40) { printf("FAIL  "); printf(__VA_ARGS__); printf("\n"); } } } while (0)
static VstTimeInfo g_time;
static bool g_play = false;
static double g_beat = 0;
static VstIntPtr host(AEffect *, VstInt32 op, VstInt32, VstIntPtr, void *, float) {
  if (op == audioMasterVersion) return 2400;
  if (op == audioMasterGetTime) return (VstIntPtr)&g_time;
  return 0;
}
typedef AEffect *(*Entry)(audioMasterCallback);
static Entry g_entry;
typedef std::vector<float> Buf;  // interleaved stereo
struct Ev { double t; int a, b, c; };

struct Synth {
  AEffect *e;
  Synth() {
    e = g_entry(host);
    e->dispatcher(e, effOpen, 0, 0, nullptr, 0);
    e->dispatcher(e, effSetSampleRate, 0, 0, nullptr, SR);
    e->dispatcher(e, effSetBlockSize, 0, 512, nullptr, 0);
    e->dispatcher(e, effSetProgram, 0, 0, nullptr, 0);
    resume();
    settle();
  }
  ~Synth() { e->dispatcher(e, effClose, 0, 0, nullptr, 0); }
  void resume() { e->dispatcher(e, effMainsChanged, 0, 1, nullptr, 0); }
  void suspend() { e->dispatcher(e, effMainsChanged, 0, 0, nullptr, 0); }
  // The browser and loader work in real time on their own thread.
  void settle(int ms = 260) { for (int i = 0; i < ms / 10; ++i) { usleep(10000); run(.003); } }
  // Turn a knob through its range until it shows t.
  bool find(const char *n, const char *t) {
    const int p = par(n);
    for (int i = 0; i < 40; ++i) { e->setParameter(e, p, (i + .5f) / 40.f); settle(60); if (text(p) == t) { settle(); return true; } }
    return false;
  }
  std::string name(int p) { char b[64] = {}; e->dispatcher(e, effGetParamName, p, 0, b, 0); return b; }
  std::string text(int p) { char b[64] = {}; e->dispatcher(e, effGetParamDisplay, p, 0, b, 0); return b; }
  int par(const char *n) { for (int i = 0; i < e->numParams; ++i) if (name(i) == n) return i; return -1; }
  bool has(const char *n) { return par(n) >= 0; }
  void set(const char *n, float v) { const int p = par(n); if (p >= 0) e->setParameter(e, p, v); }
  // Set a knob to the position whose text is t.
  void pick(const char *n, const char *t) {
    const int p = par(n);
    for (int i = 0; i <= 1200; ++i) { e->setParameter(e, p, i / 1200.f); if (text(p) == t) return; }
    CHECK(false, "%s has no '%s'", n, t);
  }
  void send(int a, int b, int c, int off = 0) {
    VstMidiEvent m = {}; m.type = kVstMidiType; m.byteSize = sizeof(m); m.deltaFrames = off;
    m.midiData[0] = (char)a; m.midiData[1] = (char)b; m.midiData[2] = (char)c;
    VstEvents ev = {}; ev.numEvents = 1; ev.events[0] = (VstEvent *)&m;
    e->dispatcher(e, effProcessEvents, 0, 0, &ev, 0);
  }
  // Runs for `secs`; ev in time order; knob called before every block.
  Buf run(double secs, std::vector<Ev> ev = {}, int block = 128, std::function<void(float)> knob = nullptr) {
    const int N = (int)(secs * SR);
    Buf o((size_t)N * 2);
    std::vector<float> l(block), r(block);
    size_t k = 0;
    for (int p = 0; p < N; p += block) {
      const int n = std::min(block, N - p);
      if (knob) knob(p / SR);
      g_time.flags = kVstTempoValid | (g_play ? kVstPpqPosValid | kVstTransportPlaying : 0);
      g_time.ppqPos = g_beat;
      if (g_play) g_beat += n * g_time.tempo / 60.0 / SR;
      for (; k < ev.size() && ev[k].t * SR < p + n; ++k) send(ev[k].a, ev[k].b, ev[k].c, std::max(0, (int)(ev[k].t * SR) - p));
      std::fill(l.begin(), l.end(), 0.f); std::fill(r.begin(), r.end(), 0.f);
      float *b[2] = {l.data(), r.data()};
      e->processReplacing(e, b, b, n);
      for (int i = 0; i < n; ++i) { o[2 * (p + i)] = l[i]; o[2 * (p + i) + 1] = r[i]; }
    }
    return o;
  }
};

static uint32_t g_rng = 1;
static float rnd() { g_rng = g_rng * 1664525u + 1013904223u; return (int32_t)g_rng / 2147483648.f; }
static int ri(int n) { return std::min(n - 1, (int)((rnd() + 1.f) * .5f * n)); }
static bool finite(const Buf &b) {
  for (float x : b) { uint32_t u; memcpy(&u, &x, 4); if ((u & 0x7F800000u) == 0x7F800000u) return false; }
  return true;
}
static float peak(const Buf &b, float t0 = 0, float t1 = 1e9f) {
  float p = 0;
  for (size_t i = (size_t)(t0 * SR) * 2; i < b.size() && i < (double)t1 * SR * 2; ++i) p = std::max(p, fabsf(b[i]));
  return p;
}
static float rmsDb(const Buf &b, float t0, float t1) {
  double s = 0; size_t n = 0;
  for (size_t i = (size_t)(t0 * SR) * 2; i < b.size() && i < (size_t)(t1 * SR) * 2; ++i, ++n) s += (double)b[i] * b[i];
  return 10.f * log10f((float)(s / std::max<size_t>(n, 1)) + 1e-14f);
}
static float dcOf(const Buf &b, float t0, float t1) {
  double s = 0; size_t n = 0;
  for (size_t i = (size_t)(t0 * SR) * 2; i < b.size() && i < (size_t)(t1 * SR) * 2; i += 2, ++n) s += b[i];
  return fabsf((float)(s / std::max<size_t>(n, 1)));
}
// Click detector: the test chord has nothing above 250 Hz, so anything left
// after three 4 kHz high-passes is a click or zipper noise.
static float clickPeak(const Buf &b, float t0, float t1) {
  const float a = 1.f - expf(-6.2831853f * 4000.f / SR);
  float z[2][3] = {}, p = 0;
  for (size_t i = 0; i < b.size() / 2; ++i)
    for (int c = 0; c < 2; ++c) {
      float x = b[2 * i + c];
      for (int k = 0; k < 3; ++k) { z[c][k] += a * (x - z[c][k]); x -= z[c][k]; }
      if (i > t0 * SR && i < t1 * SR) p = std::max(p, fabsf(x));
    }
  return p;
}
static float db(float x) { return 20.f * log10f(x + 1e-9f); }

static void writeWav(const std::string &path, const Buf &b) {
  FILE *f = fopen(path.c_str(), "wb");
  if (!f) return;
  auto w32 = [&](uint32_t v) { fwrite(&v, 4, 1, f); };
  auto w16 = [&](uint16_t v) { fwrite(&v, 2, 1, f); };
  const uint32_t n = (uint32_t)b.size() * 2;
  fwrite("RIFF", 1, 4, f); w32(36 + n); fwrite("WAVEfmt ", 1, 8, f);
  w32(16); w16(1); w16(2); w32((uint32_t)SR); w32((uint32_t)SR * 4); w16(4); w16(16);
  fwrite("data", 1, 4, f); w32(n);
  for (float x : b) w16((uint16_t)(int16_t)lrintf(std::max(-1.f, std::min(1.f, x)) * 32767.f));
  fclose(f);
}

#include "choppage_ref.h"
#include "../../Source/Engine/Akaizer.h"

static void norm(Synth &s, const char *n, float v) { s.set(n, v); }
static void stretch(Synth &s, float pct) { s.set("Stretch", logf(pct / 25.f) / logf(80.f)); }
static float lastSound(const Buf &o) { size_t k = 0; for (size_t i = 0; i < o.size() / 2; ++i) if (fabsf(o[2 * i]) > .002f) k = i; return k / SR; }

int main(int argc, char **argv) {
  if (argc < 3) return 2;
  void *lib = dlopen(argv[1], RTLD_NOW);
  if (!lib) { printf("%s\n", dlerror()); return 2; }
  g_entry = (Entry)dlsym(lib, "VSTPluginMain");
  const std::string outDir = argc > 3 ? argv[3] : "";
  g_time.tempo = 174.0; g_time.flags = kVstTempoValid;

  // The WAV itself, read here for comparison (16-bit stereo, 44-byte header).
  std::vector<int16_t> pcm;
  { FILE *f = fopen(argv[2], "rb"); fseek(f, 44, SEEK_SET); int16_t x; while (fread(&x, 2, 1, f) == 1) pcm.push_back(x); fclose(f); }
  const float secs = pcm.size() / 2 / SR;

  // 1) The same sound as Choppage, faster and slower.
  Buf src(pcm.size()); for (size_t i = 0; i < pcm.size(); ++i) src[i] = pcm[i] / 32768.f;
  double worst = -300;
  for (float st : {50.f, 100.f, 200.f, 500.f}) for (int semi : {0, -5, 7}) {
    Synth s; s.pick("Engine", "Choppage"); stretch(s, st); s.set("Pitch", (semi + 24) / 48.f); s.set("Velocity", 0); s.set("Volume", .4f); s.run(.02);
    const Buf o = s.run(std::min(8.f, secs * st / 100.f * .9f), {{0, 0x90, 60, 127}});
    const double a = apart(o, choppage(src, 800, st / 100, pow(2, semi / 12.0), o.size() / 2), o.size() / 2, .4f * .4f * 1.6f);
    worst = std::max(worst, a);
    CHECK(a < -80, "stretch %.0f pitch %d: %.1f dB from Choppage", st, semi, a);
  }
  printf("\n1) Against Choppage's own code, 50 to 500 %%: within %.0f dB\n", worst);

  // 1b) The Akaizer engine: the Mac plug-in's own file render, sample for sample.
  { int bad = 0, n = 0;
    for (float st : {50.f, 100.f, 200.f, 300.f, 500.f}) for (int cy : {800, 200}) for (int semi : {0, -5, 7}) {
      Synth s; CHECK(s.text(s.par("Engine")) == "Akaizer", "Akaizer isn't the default"); stretch(s, st); s.set("Cycle", logf(cy / 20.f) / logf(100.f)); s.set("Pitch", (semi + 24) / 48.f); s.set("Velocity", 0); s.set("Volume", .4f); s.run(.02);
      const Buf o = s.run(std::min(4.f, secs * st / 100.f * .8f), {{0, 0x90, 60, 127}});
      akaizer::Settings a; a.stretchPercent = st; a.cycleLength = cy; a.cycleFrequency = akaizer::linkedFrequency(cy);
      const std::vector<int16_t> want = akaizer::render(pcm.data(), pcm.size(), 2, SR, a, semi).samples;
      const float g = .4f * .4f * 1.6f / 32768.f; for (size_t i = 0; i < o.size() && i < want.size(); ++i, ++n) bad += fabsf(o[i] - want[i] * g) > 2e-6f;
    }
    printf("1b) The Akaizer engine against the Mac plug-in's: %d of %d samples differ\n", bad, n); CHECK(bad == 0, "the Akaizer engine isn't the original (%d of %d)", bad, n); }

  // 2) Lengths, Fit, play modes.
  { Synth s; stretch(s, 200); const float t = lastSound(s.run(8, {{0, 0x90, 60, 127}, {.1, 0x80, 60, 0}})); printf("2) One shot, 200 %%: %.2f s from %.2f s\n", t, secs); CHECK(fabsf(t - 2 * secs) < .35f, "one shot %.2f s", t); }
  { Synth s; g_time.tempo = 140; s.pick("Fit", "4 BARS"); s.run(.02); const float t = lastSound(s.run(9, {{0, 0x90, 60, 127}})); g_time.tempo = 174; printf("   Fit 4 bars at 140: %.2f s (a bar is %.2f)\n", t, 240. / 140); CHECK(fabsf(t - 4 * 240.f / 140) < .5f, "fit %.2f", t); }
  { Synth s; s.pick("Play", "GATE"); s.run(.02); const float t = lastSound(s.run(3, {{0, 0x90, 60, 127}, {.5, 0x80, 60, 0}})); CHECK(t > .4f && t < .65f, "gate %.2f", t); }
  { Synth s; s.pick("Play", "LOOP"); stretch(s, 50); s.run(.02); const Buf o = s.run(12, {{0, 0x90, 60, 127}, {9, 0x80, 60, 0}}); CHECK(rmsDb(o, 8, 9) > -40 && peak(o, 9.3, 12) == 0, "loop"); }

  // 3) Nothing sticks: note storms in every mode.
  for (const char *pl : {"GATE", "LOOP"}) for (const char *vo : {"MONO", "POLY"}) for (int seed = 1; seed <= 3; ++seed) {
    g_rng = seed * 7717; Synth s; s.pick("Play", pl); s.pick("Voices", vo); norm(s, "Key Track", 1); s.run(.02);
    std::vector<Ev> ev; std::vector<int> held;
    for (double t = 0; t < 5; t += .02 + .03 * (rnd() + 1)) { if (ri(2) || held.empty()) { const int n = 40 + ri(40); ev.push_back({t, 0x90, n, 1 + ri(127)}); held.push_back(n); } else { const int i = ri((int)held.size()); ev.push_back({t, 0x80, held[i], 0}); held.erase(held.begin() + i); } }
    double t = 5.1; if (seed == 3) ev.push_back({t, 0xB0, 123, 0}); else for (int n : held) ev.push_back({t += .001, 0x80, n, 0});
    const Buf o = s.run(7, ev, seed == 2 ? 37 : 128);
    CHECK(finite(o) && peak(o, 0, 5) > .01f && peak(o, 5.6, 7) == 0.f, "%s %s: stuck (%.4f)", pl, vo, peak(o, 5.6, 7));
  }

  // 4) Everything at random stays bounded.
  for (int seed = 1; seed <= 6; ++seed) {
    g_rng = seed * 104729; Synth s; s.set("Voices", 1); std::vector<Ev> ev; int n = 0;
    for (double t = 0; t < 20; t += .07) ev.push_back({t, ri(3) ? 0x90 : 0x80, ri(128), ri(128)});
    const Buf o = s.run(20, ev, seed % 2 ? 33 : 256, [&](float) { if (++n % 5 == 0) s.e->setParameter(s.e, ri(s.e->numParams), (rnd() + 1) * .5f); });
    CHECK(finite(o) && peak(o) <= .971f, "random: peak %.2f", peak(o));
  }

  // 5) Browsing the card.
  const std::string card = argc > 4 ? argv[4] : "";
  auto save = [](Synth &s) { void *c = nullptr; const VstIntPtr n = s.e->dispatcher(s.e, effGetChunk, 0, 0, &c, 0); return std::vector<char>((char *)c, (char *)c + n); };
  auto shown = [](Synth &s) { return s.text(s.par("Place")) + " / " + s.text(s.par("Folder")) + " / " + s.text(s.par("Sample")); };
  if (!card.empty()) {
    Synth s;
    CHECK(shown(s) == "MY WAVS / Samples / Test Br..74", "starts at %s", shown(s).c_str());
    CHECK(s.find("Sample", "Zed Add..er"), "a file added on the card isn't found");
    CHECK(s.find("Place", "Samples") && s.find("Folder", "Snares"), "folders: %s", shown(s).c_str());
    CHECK(s.text(s.par("Sample")) == "Snare A", "first file: %s", shown(s).c_str());
    CHECK(s.find("Sample", "snare b"), "capital .WAV"); 
    CHECK(peak(s.run(.3, {{0, 0x90, 60, 127}})) > .05f, "a browsed sample is silent");
    CHECK(s.find("Folder", "Many 3"), "banks of 32: %s", shown(s).c_str());
    CHECK(s.text(s.par("Sample")) == "Hit 74" && s.find("Sample", "Hit 79"), "bank 3: %s", shown(s).c_str());
    s.find("Folder", "Samples"); s.settle(); CHECK(s.text(s.par("Sample")) == "CAN'T READ", "broken file: %s", shown(s).c_str());
    s.run(8); CHECK(peak(s.run(.3, {{0, 0x90, 60, 127}})) == 0.f, "a broken file makes sound");
    CHECK(s.find("Place", "CARD") && s.text(s.par("Sample")) == "Loose", "loose files: %s", shown(s).c_str());
    CHECK(s.find("Place", "Tune_[P..a]") && s.text(s.par("Sample")) == "Pad 01", "project folder: %s", shown(s).c_str());
    CHECK(!s.find("Place", ".hidden"), "hidden folders show");

    // A resample that lands in the folder while it is open turns up by itself.
    s.find("Place", "Samples"); s.find("Folder", "Snares");
    CHECK(system(("cp '" + card + "/Loose.wav' '" + card + "/Samples/Drums/Snares/Resample.wav'").c_str()) == 0, "cp");
    s.settle(3600);
    CHECK(s.text(s.par("Sample")) == "Snare A", "a new file changed the choice: %s", shown(s).c_str());
    CHECK(s.find("Sample", "Resample"), "a new file doesn't turn up");

    // Projects remember the file, wherever it is.
    stretch(s, 333); s.run(.05); const std::vector<char> keep = save(s); const std::string was = shown(s);
    { Synth q; q.e->dispatcher(q.e, effSetChunk, 0, (VstIntPtr)keep.size(), (void *)keep.data(), 0); q.settle();
      CHECK(shown(q) == was && q.text(0) == "333%", "reload: %s, was %s", shown(q).c_str(), was.c_str());
      CHECK(peak(q.run(.3, {{0, 0x90, 60, 127}})) > .05f, "reloaded project is silent"); }
    remove((card + "/Samples/Drums/Snares/Resample.wav").c_str());
    { Synth q; q.e->dispatcher(q.e, effSetChunk, 0, (VstIntPtr)keep.size(), (void *)keep.data(), 0); q.settle();
      CHECK(q.text(q.par("Sample")) == "MISSING", "missing file: %s", shown(q).c_str());
      const std::vector<char> again = save(q);
      CHECK(std::string(again.begin(), again.end()).find("/Samples/Drums/Snares/Resample.wav") != std::string::npos, "a missing file is forgotten"); }
    printf("5) Browsing: %s; reload, missing, broken and new files all handled\n", was.c_str());

    // Reverse, and changing sample while the old one sounds.
    { Synth a; a.pick("Engine", "Choppage"); a.run(.02); a.set("Reverse", 1); a.settle(); stretch(a, 100); a.set("Velocity", 0); a.set("Volume", .4f); a.run(.02);
      const Buf o = a.run(1, {{0, 0x90, 60, 127}}); Buf rv(src.size());
      for (size_t i = 0; i < src.size() / 2; ++i) { rv[2 * i] = src[src.size() - 2 - 2 * i]; rv[2 * i + 1] = src[src.size() - 1 - 2 * i]; }
      const double d = apart(o, choppage(rv, 800, 1, 1, o.size() / 2), o.size() / 2, .4f * .4f * 1.6f);
      CHECK(d < -80, "Reverse: %.1f dB from Choppage", d); }
    { g_rng = 5; Synth a; a.set("Voices", 1); a.find("Place", "Samples"); a.find("Folder", "Many 1"); float pk = 0;
      for (int i = 0; i < 400; ++i) { a.e->setParameter(a.e, a.par(ri(6) ? "Sample" : "Folder"), (rnd() + 1) * .5f); usleep(6000 * ri(5));
        const Buf o = a.run(.02, {{0, ri(4) ? 0x90 : 0x80, 40 + ri(30), 100}}); CHECK(finite(o), "browsing while playing"); pk = std::max(pk, peak(o)); }
      CHECK(pk > .05f && pk <= .971f, "browsing while playing: peak %.2f", pk); }
  }

  // 7) LFOs, envelope, filter and matrix, on a steady tone put among the plugin's own samples.
  if (!card.empty()) {
    const std::string own = card + "/SXL/VST2 Plugins/Twisted Genetics - VST - Stretch Sampler/data";
    { Buf t((size_t)(8 * SR) * 2); for (size_t i = 0; i < t.size() / 2; ++i) t[2 * i] = t[2 * i + 1] = .5f * sinf(6.2831853f * 1000 * i / SR); writeWav(own + "/Samples/AA Tone.wav", t);
      for (size_t i = 0; i < t.size() / 2; ++i) t[2 * i] = t[2 * i + 1] = .5f * sinf(6.2831853f * 130 * i / SR); writeWav(own + "/Samples/AB Low.wav", t); }
    auto tone = [](Synth &s, const char *f) { CHECK(s.find("Sample", f), "no %s", f); stretch(s, 100); s.set("Velocity", 0); s.set("Volume", .5f); s.run(.02); };
    auto lvl = [](const Buf &o, float t) { return powf(10, rmsDb(o, t - .012f, t + .012f) / 20); };
    auto edges = [&](const Buf &o, double t0) { std::vector<double> e; bool on = false, first = true; const float top = peak(o) * .4f; const int w = 44;
      for (size_t i = (size_t)(t0 * SR); (i + w) * 2 < o.size(); i += w) { float p = 0; for (int k = 0; k < w; ++k) p = std::max(p, fabsf(o[2 * (i + k)])); const bool now = p > top; if (!first && now != on) e.push_back((now ? 1 : -1) * (i / (double)SR)); on = now; first = false; } return e; };
    auto grid = [&](const std::vector<double> &e, double t0, double half, int want, const char *what) { double w = 0; for (double t : e) { const double x = (fabs(t) - t0) / half; w = std::max(w, fabs(x - round(x)) * half); CHECK(((long)round(x) % 2 == 0) == (t > 0), "%s upside down at %.3f", what, fabs(t)); }
      CHECK(abs((int)e.size() - want) <= 1 && w < .005, "%s: %d edges, not %d, %.1f ms out", what, (int)e.size(), want, w * 1000); printf("   %-32s %3d edges, within %.1f ms\n", what, (int)e.size(), w * 1000); };
    printf("7) Modulation\n");
    const double beat = 60 / 174.;
    { Synth s; tone(s, "AA Tone"); s.set("Cycle", .55f); s.pick("L1 Shape", "Square"); s.pick("Source 1", "LFO 1"); s.pick("Dest 1", "Volume"); s.set("Amount 1", 1);
      s.pick("L1 Run", "Sync"); s.run(.02); s.pick("L1 Rate", "1/8"); s.run(.02); g_play = true; g_beat = 3.3; grid(edges(s.run(4, {{.137, 0x90, 60, 127}}), .25), -3.3 * beat, beat / 4, 43, "Sync 1/8, song from beat 3.3"); g_play = false;
      s.pick("L1 Run", "Sync Trg"); s.run(.5); s.pick("L1 Rate", "1/4 T"); s.run(.02); grid(edges(s.run(4, {{.337, 0x90, 60, 127}}), .39), .337, beat / 3, 31, "Sync Trg 1/4 T from the note");
      s.pick("L1 Run", "One Shot"); s.run(.02); s.pick("L1 Rate", "2.0 Hz"); s.run(.02); const auto e = edges(s.run(4, {{.2, 0x90, 60, 127}, {2, 0x90, 60, 127}}), .26); CHECK(e.size() == 3 && e[0] < 0 && e[1] > 0 && e[2] < 0, "One Shot: %d edges", (int)e.size()); }
    { Synth s; tone(s, "AA Tone"); s.pick("Source 1", "Env"); s.pick("Dest 1", "Volume"); s.set("Amount 1", 1); s.set("E Attack", .5f); s.set("E Decay", .3f); s.set("E Sustain", .5f); s.set("E Release", .2f); s.run(.02);
      std::string a = s.text(s.par("E Attack")); const float at = (float)atof(a.c_str()) * (a.find("ms") == std::string::npos ? 1 : .001f);
      const Buf o = s.run(5, {{0, 0x90, 60, 127}, {3.5, 0x80, 60, 0}}); const float top = lvl(o, at) / .985f;
      printf("   Env: attack %s, %.2f halfway, %.2f held at 50 %%, %.3f after release\n", a.c_str(), lvl(o, at / 2) / top, lvl(o, 3.4f) / top, lvl(o, 4.8f) / top);
      CHECK(fabsf(lvl(o, at / 2) / top - .5f) < .06f && fabsf(lvl(o, 3.4f) / top - .5f) < .05f && lvl(o, 4.8f) / top < .02f, "Env shape");
      s.set("E Sustain", 0); s.set("E Attack", .2f); s.pick("E Loop", s.text(s.par("Key Track")) == "Off" ? "On" : "On"); s.set("E Decay", .3f); s.run(.02); const Buf l = s.run(5, {{0, 0x90, 60, 127}}); int ups = 0; for (float t = .1f; t < 4.8f; t += .02f) if (lvl(l, t) > .5f * peak(l) * .7f && lvl(l, t - .02f) <= .5f * peak(l) * .7f) ++ups; CHECK(ups >= 3, "E Loop: %d rounds", ups); }
    // every source and every destination
    auto diff = [&](const char *src, const char *dst, float amt) { Buf o[2]; for (int k = 0; k < 2; ++k) { Synth s; stretch(s, 200); s.set("Volume", .5f); s.pick("Filter", "LP 24"); s.set("Cutoff", .527f); s.set("Reso", .3f); s.pick("L1 Run", "Trig"); s.pick("L2 Run", "Trig"); s.set("L1 Rate", .6f); s.set("L2 Rate", .7f); s.set("E Attack", .3f); s.set("E Decay", .5f);
          if (std::string(dst).find("Rate") != std::string::npos) { s.pick("Source 2", dst[1] == '1' ? "LFO 1" : "LFO 2"); s.pick("Dest 2", "Cutoff"); s.set("Amount 2", .8f); }
          s.pick("Source 1", src); s.pick("Dest 1", dst); s.set("Amount 1", k ? amt : .5f); s.run(.05); o[k] = s.run(1.2, {{0, 0xB0, 1, 90}, {0, 0xD0, 90, 0}, {.05, 0x90, 67, 60}}); }
        CHECK(finite(o[1]) && peak(o[1]) <= .971f, "%s to %s", src, dst); double d = 0, r = 0; for (size_t i = 0; i < o[0].size(); ++i) { d += pow(o[0][i] - o[1][i], 2); r += pow(o[0][i], 2); } return 10 * log10(d / r + 1e-12); };
    for (const char *x : {"LFO 1", "LFO 2", "Env", "Velocity", "Key", "Wheel", "Pressure", "Random"}) { const double d = diff(x, "Cutoff", .9f); CHECK(d > -30, "%s does nothing (%.0f dB)", x, d); }
    for (const char *x : {"Cutoff", "Reso", "Pitch", "Volume", "Stretch", "Cycle", "L1 Rate", "L2 Rate"}) { const double d = diff("LFO 2", x, .9f); CHECK(d > -30, "%s does nothing (%.0f dB)", x, d); }
    { const double d = diff("Velocity", "Start", .8f); CHECK(d > -20, "Start does nothing (%.0f dB)", d); }
    { Synth s; s.pick("Source 1", "LFO 1"); s.pick("Dest 1", "Cutoff"); s.set("Amount 1", .2f); s.set("Cutoff", .49f); s.run(.05); Synth q; const float a = rmsDb(s.run(1, {{0, 0x90, 60, 127}}), 0, 1), b = rmsDb(q.run(1, {{0, 0x90, 60, 127}}), 0, 1); CHECK(a < b - 1, "the filter should come on by itself when something is sent to it (%.1f, %.1f)", a, b); }
    // the knobs that should be heard as soon as they are turned
    for (const char *k : {"Cutoff", "LFO Cut", "Env Cut"}) for (int dir : {0, 1}) { if (k[0] == 'C' && dir) continue;
      Synth a, b; b.set(k, k[0] == 'C' ? .5f : (dir ? .9f : .1f)); b.run(.05); const Buf x = a.run(1, {{0, 0x90, 60, 127}}), y = b.run(1, {{0, 0x90, 60, 127}}); double d = 0, r = 0; for (size_t i = 0; i < x.size(); ++i) { d += pow(x[i] - y[i], 2); r += pow(x[i], 2); }
      CHECK(10 * log10(d / r) > -25, "%s alone does nothing (%.0f dB)", k, 10 * log10(d / r)); }
    // clicks, on a dark tone
    auto clicks = [&](const char *what, std::function<void(Synth &)> f, std::function<void(Synth &, float)> mv, float lim) { Synth s; tone(s, "AB Low"); f(s); s.run(.05); const Buf o = s.run(4, {{0, 0x90, 60, 127}}, 128, [&](float t) { if (mv && t > 1) mv(s, t); }); const float c = db(clickPeak(o, .3f, 3.9f) / std::max(.05f, peak(o))); printf("   %-32s %6.1f dB above 4 kHz\n", what, c); CHECK(c < lim, "%s: %.1f dB", what, c); };
    auto tri = [](float t) { const float p = fmodf(t, 1.f); return p < .5f ? 2 * p : 2 - 2 * p; };
    clicks("nothing moving", [](Synth &) {}, nullptr, -44);
    clicks("Filter switched", [](Synth &s) { s.set("Cutoff", .377f); }, [&](Synth &s, float t) { s.set("Filter", ((int)(t * 4) % 2) ? .25f : 0); }, -40);
    clicks("Cutoff swept", [](Synth &s) { s.pick("Filter", "LP 24"); }, [&](Synth &s, float t) { s.set("Cutoff", .3f + .4f * tri(t)); }, -44);
    clicks("square LFO on Cutoff", [](Synth &s) { s.pick("L1 Shape", "Square"); s.pick("Source 1", "LFO 1"); s.pick("Dest 1", "Cutoff"); s.set("Amount 1", .65f); s.set("Cutoff", .377f); }, nullptr, -40);
    clicks("square LFO on Volume", [](Synth &s) { s.pick("L1 Shape", "Square"); s.pick("Source 1", "LFO 1"); s.pick("Dest 1", "Volume"); s.set("Amount 1", 1); }, nullptr, -40);
    clicks("sine LFO on Pitch", [](Synth &s) { s.pick("Source 1", "LFO 1"); s.pick("Dest 1", "Pitch"); s.set("Amount 1", .65f); }, nullptr, -40);

    // 8) Presets.
    printf("8) Presets\n");
    auto all = [](Synth &s) { std::vector<std::string> t; for (int i = 0; i < s.par("My Preset"); ++i) t.push_back(s.name(i) + "=" + s.text(i)); return t; };
    auto differ = [](const std::vector<std::string> &a, const std::vector<std::string> &b) { std::string d; for (size_t i = 0; i < a.size(); ++i) if (a[i] != b[i]) d += a[i] + " -> " + b[i] + "; "; return d; };
    auto slot = [](Synth &s, int k) { s.e->setParameter(s.e, s.par("My Preset"), (k - 1) / 31.f); s.settle(60); };
    auto press = [](Synth &s, const char *t) { s.pick("Load/Save", t); s.settle(900); const std::string said = s.text(s.par("Load/Save")); s.set("Load/Save", .5f); s.settle(60); return said; };
    CHECK(system(("rm -f '" + own + "'/*.preset; cp '" + card + "/Loose.wav' '" + card + "/Samples/Drums/Snares/Gone Soon.wav'").c_str()) == 0, "rm");
    std::vector<std::string> was; std::string text1;
    { Synth s; s.find("Place", "Samples"); s.find("Folder", "Snares"); CHECK(s.find("Sample", "Gone Soon"), "no file");
      stretch(s, 340); s.set("Cycle", .4f); s.set("Pitch", .3f); s.set("Start", .1f); s.set("End", .8f); s.pick("Play", "LOOP"); s.pick("Voices", "POLY"); s.pick("Filter", "BAND"); s.set("Cutoff", .6f); s.set("E Attack", .3f); s.pick("L1 Run", "Sync"); s.pick("L1 Rate", "1/16"); s.pick("Source 3", "LFO 2"); s.pick("Dest 3", "Cycle"); s.set("Amount 3", .8f); s.settle();
      was = all(s); slot(s, 3); CHECK(s.text(s.par("My Preset")) == "3 Empty", "slot: %s", s.text(s.par("My Preset")).c_str());
      const std::string a = press(s, "SAVE"); text1 = s.text(s.par("My Preset")); CHECK(a == "SAVED" && text1 == "3 Gone Soon", "%s, %s", a.c_str(), text1.c_str());
      slot(s, 4); s.pick("Name", "Amen"); press(s, "SAVE"); CHECK(s.text(s.par("My Preset")) == "4 Amen", "named: %s", s.text(s.par("My Preset")).c_str());
      // everything changed, then loaded; with the knob starting from the SAVE end, as after a save
      s.find("Place", "MY WAVS"); stretch(s, 100); s.pick("Filter", "OFF"); s.set("Amount 3", .5f); s.pick("Play", "GATE"); s.settle(); CHECK(!differ(was, all(s)).empty(), "nothing changed");
      slot(s, 3); { const int p = s.par("Load/Save"); const long before = [&] { FILE *f = popen(("stat -c %Y.%i '" + own + "/Preset 3.preset'").c_str(), "r"); char b[64] = {}; if (fgets(b, 64, f)) {} pclose(f); return (long)std::hash<std::string>()(b); }();
        for (int i = 0; i <= 40; ++i) { s.e->setParameter(s.e, p, .98f - .98f * i / 40); s.settle(20); } s.settle(900);
        const long after = [&] { FILE *f = popen(("stat -c %Y.%i '" + own + "/Preset 3.preset'").c_str(), "r"); char b[64] = {}; if (fgets(b, 64, f)) {} pclose(f); return (long)std::hash<std::string>()(b); }();
        CHECK(before == after, "turning to LOAD saved over it"); CHECK(s.text(p) == "LOADED", "LOAD says %s", s.text(p).c_str()); }
      CHECK(differ(was, all(s)).empty(), "loaded: %s", differ(was, all(s)).c_str()); CHECK(peak(s.run(.3, {{0, 0x90, 60, 127}})) > .02f, "loaded preset is silent");
      s.set("Load/Save", .5f); s.settle(60); slot(s, 9); CHECK(press(s, "LOAD") == "EMPTY" && differ(was, all(s)).empty(), "an empty slot"); }
    { Synth s; CHECK([&] { slot(s, 3); return s.text(s.par("My Preset")); }() == "3 Gone Soon", "after a restart"); press(s, "LOAD"); CHECK(differ(was, all(s)).empty(), "after a restart: %s", differ(was, all(s)).c_str());
      // a project saved while the knob stands on SAVE doesn't press it when opened
      s.find("Place", "MY WAVS"); s.pick("Load/Save", "SAVE"); const std::vector<char> pj = save(s); s.set("Load/Save", .5f); s.settle(60);
      Synth q; q.e->dispatcher(q.e, effSetChunk, 0, (VstIntPtr)pj.size(), (void *)pj.data(), 0); q.settle(1500); CHECK(q.text(q.par("Load/Save")) == "SAVE", "a project pressed SAVE by itself"); }
    // the sample goes: the settings stay, and another sample can be picked
    remove((card + "/Samples/Drums/Snares/Gone Soon.wav").c_str());
    { Synth s; slot(s, 3); press(s, "LOAD"); std::vector<std::string> now = all(s); CHECK(s.text(s.par("Sample")) == "MISSING", "missing: %s", shown(s).c_str());
      const std::string d = differ(was, now); CHECK(d.find("Sample=") == 0 && d.find("; ") == d.size() - 2, "with the sample missing: %s", d.c_str());
      CHECK(s.find("Sample", "Snare A") && peak(s.run(.5, {{0, 0x90, 60, 127}})) > .02f, "another sample in its place");
      now = all(s); const std::string d2 = differ(was, now); CHECK(d2.find("Sample=") == 0 && d2.find("; ") == d2.size() - 2, "after picking another: %s", d2.c_str());
      // a damaged file is an empty slot
      CHECK(system(("head -c 300 '" + own + "/Preset 4.preset' > '" + own + "/Preset 5.preset'; head -c 5000 /dev/urandom > '" + own + "/Preset 6.preset'").c_str()) == 0, "head"); s.set("Load/Save", .5f); s.settle(60);
      for (int k : {5, 6}) { slot(s, k); CHECK(press(s, "LOAD") == "EMPTY", "damaged file %d", k); } }
    printf("   saved, restarted, missing sample, damaged file, by hand: done\n");
  }

  // 6) Text, stereo, CPU.
  { Synth s; for (int p = 0; p < s.e->numParams; ++p) { CHECK(s.name(p).size() <= 9, "name"); for (int i = 0; i <= 200; ++i) { s.e->setParameter(s.e, p, i / 200.f); if (p >= 3 && p <= 5) { if (i % 10) continue; s.settle(40); } const std::string t = s.text(p); CHECK(!t.empty() && t.size() <= (p >= 3 && p <= 5 ? 11u : (s.name(p) == "My Preset" ? 14u : 8u)), "%s: %s", s.name(p).c_str(), t.c_str()); } } }
  { Synth s; s.pick("Voices", "POLY"); norm(s, "Key Track", 1); stretch(s, 800); s.run(.02);
    const auto a = std::chrono::steady_clock::now(); s.pick("Source 1", "LFO 1"); s.pick("Dest 1", "Cutoff"); s.set("Amount 1", .7f); s.run(5, {{0, 0x90, 48, 127}, {0, 0x90, 55, 127}, {0, 0x90, 63, 127}, {0, 0x90, 67, 127}});
    printf("6) CPU, 4 notes at different pitches with the filter moving: %.2f %% of real time on this machine\n", std::chrono::duration<double>(std::chrono::steady_clock::now() - a).count() / 5 * 100); }

  if (!outDir.empty()) { struct { const char *n; float st; int pi; } d[] = {{"sampler_50pct", 50, 0}, {"sampler_200pct", 200, 0}, {"sampler_400pct_down7", 400, -7}};
    for (auto &x : d) { Synth s; stretch(s, x.st); s.set("Pitch", (x.pi + 24) / 48.f); s.run(.02); writeWav(outDir + "/" + x.n + ".wav", s.run(6, {{0, 0x90, 60, 110}})); } }
  printf("\n%d checks passed, %d failed\n", g_pass, g_fail);
  return g_fail ? 1 : 0;
}
