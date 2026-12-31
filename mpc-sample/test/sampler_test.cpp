// Tests the Stretch Sampler through its VST2 entry point, from a folder laid out as
// SXL lays it out.  ./sampler_test <plugin .so> <Test Break 174.wav> [outdir]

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
    for (int i = 0; i < 100 && text(3) != "Test Br..74"; ++i) usleep(10000);
    usleep(150000);  // samples load on their own thread
    run(.02);
  }
  ~Synth() { e->dispatcher(e, effClose, 0, 0, nullptr, 0); }
  void resume() { e->dispatcher(e, effMainsChanged, 0, 1, nullptr, 0); }
  void suspend() { e->dispatcher(e, effMainsChanged, 0, 0, nullptr, 0); }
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

  // 1) The same samples as the Mac plug-in's engine, faster and slower.
  for (float st : {50.f, 100.f, 200.f, 500.f}) for (int semi : {0, -5, 7}) {
    Synth s; stretch(s, st); s.set("Pitch", (semi + 24) / 48.f); s.set("Velocity", 0); s.set("Volume", .4f); s.run(.02);
    const Buf o = s.run(std::min(8.f, secs * st / 100.f * .9f), {{0, 0x90, 60, 127}});
    akaizer::Settings a; a.stretchPercent = st; a.cycleLength = 800; a.cycleFrequency = akaizer::linkedFrequency(800);
    const auto ref = akaizer::render(pcm.data(), pcm.size(), 2, SR, a, semi);
    const float g = .4f * .4f * 1.6f; long long diff = 0; const size_t n = std::min(o.size(), ref.samples.size());
    for (size_t i = 0; i < n; ++i) diff += lrintf(o[i] / g * 32768.f) != ref.samples[i];
    CHECK(diff == 0, "stretch %.0f pitch %d: %lld of %zu samples differ from the Mac engine", st, semi, diff, n);
  }
  printf("\n1) Output identical to the Mac engine at 50 to 500 %%, pitch -5 to +7\n");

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

  // 5) A project finds its sample by name; an edited sound comes back.
  { Synth s; const int p = s.par("Sample"); s.e->setParameter(s.e, p, 1.f); stretch(s, 333); s.run(.05); const std::string name = s.text(p);
    void *c = nullptr; const VstIntPtr n = s.e->dispatcher(s.e, effGetChunk, 0, 0, &c, 0); std::vector<char> keep((char *)c, (char *)c + n);
    Synth q; q.e->dispatcher(q.e, effSetChunk, 0, n, keep.data(), 0); q.run(.05);
    for (int i = 0; i < s.e->numParams; ++i) CHECK(s.text(i) == q.text(i), "reload: %s %s / %s", s.name(i).c_str(), s.text(i).c_str(), q.text(i).c_str());
    printf("5) Project reload keeps \"%s\"\n", name.c_str()); }

  // 6) Text, stereo, CPU.
  { Synth s; for (int p = 0; p < s.e->numParams; ++p) { CHECK(s.name(p).size() <= 9, "name"); for (int i = 0; i <= 200; ++i) { s.e->setParameter(s.e, p, i / 200.f); const std::string t = s.text(p); CHECK(!t.empty() && t.size() <= (p == 3 ? 11u : 8u), "%s: %s", s.name(p).c_str(), t.c_str()); } } }
  { Synth s; s.pick("Voices", "POLY"); norm(s, "Key Track", 1); stretch(s, 800); s.run(.02);
    const auto a = std::chrono::steady_clock::now(); s.run(5, {{0, 0x90, 48, 127}, {0, 0x90, 55, 127}, {0, 0x90, 63, 127}, {0, 0x90, 67, 127}});
    printf("6) CPU, 4 notes at different pitches: %.2f %% of real time on this machine\n", std::chrono::duration<double>(std::chrono::steady_clock::now() - a).count() / 5 * 100); }

  if (!outDir.empty()) { struct { const char *n; float st; int pi; } d[] = {{"sampler_50pct", 50, 0}, {"sampler_200pct", 200, 0}, {"sampler_400pct_down7", 400, -7}};
    for (auto &x : d) { Synth s; stretch(s, x.st); s.set("Pitch", (x.pi + 24) / 48.f); s.run(.02); writeWav(outDir + "/" + x.n + ".wav", s.run(6, {{0, 0x90, 60, 110}})); } }
  printf("\n%d checks passed, %d failed\n", g_pass, g_fail);
  return g_fail ? 1 : 0;
}
