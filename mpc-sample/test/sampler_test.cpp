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
static double g_beat = 0, g_tick = 0;  // g_tick: a host whose song position moves in steps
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
      g_time.ppqPos = g_tick > 0 ? floor(g_beat / g_tick) * g_tick : g_beat;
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
    Synth s; stretch(s, st); s.set("Pitch", (semi + 24) / 48.f); s.set("Velocity", 0); s.set("Volume", .4f); s.run(.02);
    const Buf o = s.run(std::min(8.f, secs * st / 100.f * .9f), {{0, 0x90, 60, 127}});
    const double a = apart(o, choppage(src, 800, st / 100, pow(2, semi / 12.0), o.size() / 2), o.size() / 2, .4f * .4f * 1.6f);
    worst = std::max(worst, a);
    CHECK(a < -80, "stretch %.0f pitch %d: %.1f dB from Choppage", st, semi, a);
  }
  printf("\n1) Against Choppage's own code, 50 to 500 %%: within %.0f dB\n", worst);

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
    { Synth a; a.run(.02); a.set("Reverse", 1); a.settle(); stretch(a, 100); a.set("Velocity", 0); a.set("Volume", .4f); a.run(.02);
      const Buf o = a.run(1, {{0, 0x90, 60, 127}}); Buf rv(src.size());
      for (size_t i = 0; i < src.size() / 2; ++i) { rv[2 * i] = src[src.size() - 2 - 2 * i]; rv[2 * i + 1] = src[src.size() - 1 - 2 * i]; }
      const double d = apart(o, choppage(rv, 800, 1, 1, o.size() / 2), o.size() / 2, .4f * .4f * 1.6f);
      CHECK(d < -80, "Reverse: %.1f dB from Choppage", d); }
    { g_rng = 5; Synth a; a.set("Voices", 1); a.find("Place", "Samples"); a.find("Folder", "Many 1"); float pk = 0;
      for (int i = 0; i < 400; ++i) { a.e->setParameter(a.e, a.par(ri(6) ? "Sample" : "Folder"), (rnd() + 1) * .5f); usleep(6000 * ri(5));
        const Buf o = a.run(.02, {{0, ri(4) ? 0x90 : 0x80, 40 + ri(30), 100}}); CHECK(finite(o), "browsing while playing"); pk = std::max(pk, peak(o)); }
      CHECK(pk > .05f && pk <= .971f, "browsing while playing: peak %.2f", pk); }
  }

  // 5b) Filter, LFO and envelope.
  auto apartDb = [](const Buf &x, const Buf &y) { double d = 0, r = 0; for (size_t i = 0; i < x.size(); ++i) { d += pow(x[i] - y[i], 2); r += pow(x[i], 2); } return 10 * log10(d / r + 1e-20); };
  auto hit = [](Synth &s) { s.run(.1); return s.run(2, {{.1, 0x90, 60, 127}, {.8, 0x90, 60, 100}}); };
  { Synth a; const Buf dry = hit(a);
    for (const char *k : {"Shape", "Rate", "Run", "Decay", "Shape 2", "Rate 2", "Run 2"}) { Synth b; b.set(k, .9f); CHECK(apartDb(dry, hit(b)) < -180, "%s alone changes the sound", k); }
    struct { const char *k; float v; } on[] = {{"Cutoff", .5f}, {"LFO Amt", .9f}, {"LFO Amt", .1f}, {"Env Amt", .9f}, {"Env Amt", .1f}, {"Filter", 1}, {"Filter", .67f}, {"Str Amt", .8f}, {"Str Amt", .2f}, {"Cyc Amt", .8f}, {"Cyc Amt", .2f}, {"Pit Amt", .8f}};
    for (auto &x : on) { Synth b; b.set(x.k, x.v); const Buf o = hit(b); CHECK(finite(o) && peak(o) <= .971f && apartDb(dry, o) > -20, "%s at %.1f does nothing (%.0f dB)", x.k, x.v, apartDb(dry, o)); }
    // each LFO knob matters once LFO Amt is up
    Synth c; c.set("LFO Amt", 1); const Buf moved = hit(c);
    for (const char *k : {"Shape", "Rate", "Run"}) { Synth b; b.set("LFO Amt", 1); b.set(k, .1f); if (k[0] == 'S') b.set(k, .57f); CHECK(apartDb(moved, hit(b)) > -20, "%s does nothing with LFO Amt up", k); }
    for (const char *to : {"Str Amt", "Cyc Amt"}) { Synth d; d.set(to, 1); const Buf m2 = hit(d); for (const char *k : {"Shape 2", "Rate 2", "Run 2"}) { Synth b; b.set(to, 1); b.set(k, k[0] == 'S' ? .57f : .1f); CHECK(apartDb(m2, hit(b)) > -20, "%s does nothing to %s", k, to); } }
    // held at the top of a square, LFO 2 is the same as turning the knob: Stretch 100 -> 400 %, Cycle 100 -> 800
    for (int k = 0; k < 2; ++k) { Synth b, w; for (Synth *s : {&b, &w}) { stretch(*s, k ? 200 : 100); s->set("Cycle", logf((k ? 100 : 800) / 20.f) / logf(100.f)); }
      b.pick("Shape 2", "SQUARE"); b.pick("Run 2", "TRIG"); b.pick("Rate 2", "0.10 Hz"); b.set(k ? "Cyc Amt" : "Str Amt", 1); if (k) w.set("Cycle", logf(40.f) / logf(100.f)); else stretch(w, 400);
      const double d = apartDb(hit(w), hit(b)); printf("5b) LFO 2 at the top of %s against the knob: %.0f dB\n", k ? "Cycle" : "Stretch", d); CHECK(d < -40, "LFO 2 depth on %s (%.0f dB)", k ? "Cycle" : "Stretch", d); }
    { Synth b; b.set("Cutoff", .3f); b.run(.05); b.set("Cutoff", 1); b.run(1); CHECK(apartDb(dry, hit(b)) < -180, "opened again, the filter isn't out of the way"); }
    Synth t; const char *want[] = {"0.02 Hz", "8 BARS"}; for (int k = 0; k < 2; ++k) { t.pick("Run", k ? "SYNC" : "FREE"); t.set("Rate", 0); t.run(.02); CHECK(t.text(t.par("Rate")) == want[k], "LFO Rate reads %s", t.text(t.par("Rate")).c_str()); } }
  // clicks: a dark tone, sharp LFO, knobs swept
  if (!card.empty()) {
    const std::string own = card + "/SXL/VST2 Plugins/Twisted Genetics - VST - Stretch Sampler/data/Samples/AB Low.wav";
    Buf t((size_t)(8 * SR) * 2); for (size_t i = 0; i < t.size() / 2; ++i) t[2 * i] = t[2 * i + 1] = .5f * sinf(6.2831853f * 130 * i / SR); writeWav(own, t);
    struct { const char *n; std::function<void(Synth &)> f; std::function<void(Synth &, float)> mv; } c[] = {
      {"nothing", [](Synth &) {}, nullptr},
      {"square LFO", [](Synth &s) { s.set("Cutoff", .6f); s.pick("Shape", "SQUARE"); s.set("LFO Amt", .9f); }, nullptr},
      {"Cutoff swept", [](Synth &) {}, [](Synth &s, float x) { const float p = fmodf(x, 1.f); s.set("Cutoff", .3f + .7f * (p < .5f ? 2 * p : 2 - 2 * p)); }},
      {"LFO 2 on Pitch", [](Synth &s) { s.pick("Rate 2", "1/8"); s.set("Pit Amt", .8f); }, nullptr},
      {"LFO 2 on Stretch", [](Synth &s) { s.pick("Rate 2", "1/8"); s.set("Str Amt", 1); }, nullptr},
      {"LFO 2 on Cycle", [](Synth &s) { s.pick("Shape 2", "SQUARE"); s.pick("Rate 2", "1/8"); s.set("Cyc Amt", .75f); }, nullptr},
      {"LFO Amt on and off", [](Synth &s) { s.set("Cutoff", .5f); }, [](Synth &s, float x) { s.set("LFO Amt", (int)(x * 3) % 2 ? .8f : .5f); }}};
    for (auto &x : c) { Synth s; CHECK(s.find("Sample", "AB Low"), "no tone"); stretch(s, 100); s.set("Velocity", 0); x.f(s); s.run(.05);
      const Buf o = s.run(4, {{0, 0x90, 60, 127}}, 128, [&](float q) { if (x.mv && q > 1) x.mv(s, q); }); const float d = 20 * log10f(clickPeak(o, .3f, 3.9f) / std::max(.05f, peak(o)) + 1e-9f);
      printf("5b) clicks, %-20s %6.1f dB\n", x.n, d); CHECK(d < -40, "%s clicks (%.0f dB)", x.n, d); }
    // the same as a real player might: a stepping song position, a looping song, notes over notes, resonance
    struct Hard { const char *n; std::function<void(Synth &)> f; double tick; bool loop, notes; };
    const Hard h[] = {
      {"plain retrigger", [](Synth &) {}, 0, false, true},
      {"sine, smooth song", [](Synth &s) { s.set("LFO Amt", 1); }, 0, false, false},
      {"sine, song in 1/96", [](Synth &s) { s.set("LFO Amt", 1); }, 1 / 96., false, false},
      {"sine, song in 1/24", [](Synth &s) { s.set("LFO Amt", 1); }, 1 / 24., false, false},
      {"fast sine, in 1/96", [](Synth &s) { s.set("LFO Amt", 1); s.pick("Rate", "1/16"); }, 1 / 96., false, false},
      {"song loops", [](Synth &s) { s.set("LFO Amt", 1); s.pick("Rate", "1/2 D"); }, 0, true, false},
      {"sine, Reso 80", [](Synth &s) { s.set("LFO Amt", 1); s.set("Cutoff", .6f); s.set("Reso", .8f); }, 0, false, false},
      {"square", [](Synth &s) { s.set("LFO Amt", 1); s.set("Cutoff", .6f); s.pick("Shape", "SQUARE"); s.pick("Rate", "1/8"); }, 0, false, false},
      {"square, Reso 80", [](Synth &s) { s.set("LFO Amt", 1); s.set("Cutoff", .6f); s.set("Reso", .8f); s.pick("Shape", "SQUARE"); s.pick("Rate", "1/8"); }, 0, false, false},
      {"saw, Reso 50", [](Synth &s) { s.set("LFO Amt", 1); s.set("Cutoff", .6f); s.set("Reso", .5f); s.pick("Shape", "SAW DN"); s.pick("Rate", "1/8"); }, 0, false, false},
      {"TRIG retriggered", [](Synth &s) { s.set("LFO Amt", 1); s.set("Cutoff", .6f); s.pick("Shape", "SAW DN"); s.pick("Run", "SYNC TRG"); }, 0, false, true},
      {"LFO 2 TRIG on Pitch", [](Synth &s) { s.set("Pit Amt", 1); s.pick("Shape 2", "SAW DN"); s.pick("Run 2", "SYNC TRG"); s.pick("Rate 2", "1/4"); }, 0, false, true}};
    writeWav(own, t);
    for (auto &x : h) { Synth s; CHECK(s.find("Sample", "AB Low"), "no tone"); stretch(s, 100); s.set("Velocity", 0); s.set("Attack", .2f); x.f(s); s.run(.05); std::vector<Ev> ev; for (int i = 0; i < (x.notes ? 30 : 1); ++i) ev.push_back({i * .13, 0x90, 60, 127});
      g_play = true; g_beat = 0; g_tick = x.tick; const Buf o = s.run(4, ev, 128, [&](float) { if (x.loop && g_beat >= 1.7) g_beat -= 1.7; }); g_play = false; g_tick = 0;
      const float d = 20 * log10f(clickPeak(o, .3f, 3.9f) / std::max(.05f, peak(o)) + 1e-9f); printf("5c) %-24s %6.1f dB\n", x.n, d); CHECK(d < -60, "%s clicks (%.0f dB)", x.n, d); }
    remove(own.c_str()); }

  if (!card.empty()) {
    const std::string own = card + "/SXL/VST2 Plugins/Twisted Genetics - VST - Stretch Sampler/data";
    // 8) Presets.
    printf("8) Presets\n");
    auto all = [](Synth &s) { std::vector<std::string> t; for (int i = 0; i < s.par("Slot"); ++i) t.push_back(s.name(i) + "=" + s.text(i)); return t; };
    auto differ = [](const std::vector<std::string> &a, const std::vector<std::string> &b) { std::string d; for (size_t i = 0; i < a.size(); ++i) if (a[i] != b[i]) d += a[i] + " -> " + b[i] + "; "; return d; };
    auto slot = [](Synth &s, int k) { s.e->setParameter(s.e, s.par("Slot"), (k - 1) / 31.f); s.settle(60); };
    auto press = [](Synth &s, const char *t) { s.pick("Action", t); s.settle(900); const std::string said = s.text(s.par("Action")); s.set("Action", .5f); s.settle(60); return said; };
    CHECK(system(("rm -f '" + own + "'/*.preset; cp '" + card + "/Loose.wav' '" + card + "/Samples/Drums/Snares/Gone Soon.wav'").c_str()) == 0, "rm");
    std::vector<std::string> was; std::string text1;
    { Synth s; s.find("Place", "Samples"); s.find("Folder", "Snares"); CHECK(s.find("Sample", "Gone Soon"), "no file");
      stretch(s, 340); s.set("Cycle", .4f); s.set("Pitch", .3f); s.set("Start", .1f); s.set("End", .8f); s.pick("Play", "LOOP"); s.pick("Voices", "POLY"); s.pick("Filter", "BAND"); s.set("Cutoff", .6f); s.set("Decay", .3f); s.pick("Run", "SYNC TRG"); s.pick("Rate", "1/16"); s.pick("Shape 2", "S+H"); s.set("Cyc Amt", .8f); s.set("LFO Amt", .9f); s.settle();
      was = all(s); slot(s, 3); CHECK(s.text(s.par("Slot")) == "3 Empty", "slot: %s", s.text(s.par("Slot")).c_str());
      const std::string a = press(s, "SAVE"); text1 = s.text(s.par("Slot")); CHECK(a == "SAVED" && text1 == "3 Gone Soon", "%s, %s", a.c_str(), text1.c_str());
      slot(s, 4); s.pick("Name", "Amen"); press(s, "SAVE"); CHECK(s.text(s.par("Slot")) == "4 Amen", "named: %s", s.text(s.par("Slot")).c_str());
      // everything changed, then loaded; with the knob starting from the SAVE end, as after a save
      s.find("Place", "MY WAVS"); stretch(s, 100); s.pick("Filter", "LP 24"); s.set("Cyc Amt", .5f); s.pick("Play", "GATE"); s.settle(); CHECK(!differ(was, all(s)).empty(), "nothing changed");
      slot(s, 3); { const int p = s.par("Action"); const long before = [&] { FILE *f = popen(("stat -c %Y.%i '" + own + "/Preset 3.preset'").c_str(), "r"); char b[64] = {}; if (fgets(b, 64, f)) {} pclose(f); return (long)std::hash<std::string>()(b); }();
        for (int i = 0; i <= 40; ++i) { s.e->setParameter(s.e, p, .98f - .98f * i / 40); s.settle(20); } s.settle(900);
        const long after = [&] { FILE *f = popen(("stat -c %Y.%i '" + own + "/Preset 3.preset'").c_str(), "r"); char b[64] = {}; if (fgets(b, 64, f)) {} pclose(f); return (long)std::hash<std::string>()(b); }();
        CHECK(before == after, "turning to LOAD saved over it"); CHECK(s.text(p) == "LOADED", "LOAD says %s", s.text(p).c_str()); }
      CHECK(differ(was, all(s)).empty(), "loaded: %s", differ(was, all(s)).c_str()); CHECK(peak(s.run(.3, {{0, 0x90, 60, 127}})) > .02f, "loaded preset is silent");
      s.set("Action", .5f); s.settle(60); slot(s, 9); CHECK(press(s, "LOAD") == "EMPTY" && differ(was, all(s)).empty(), "an empty slot"); }
    { Synth s; CHECK([&] { slot(s, 3); return s.text(s.par("Slot")); }() == "3 Gone Soon", "after a restart"); press(s, "LOAD"); CHECK(differ(was, all(s)).empty(), "after a restart: %s", differ(was, all(s)).c_str());
      // a project saved while the knob stands on SAVE doesn't press it when opened
      s.find("Place", "MY WAVS"); s.pick("Action", "SAVE"); const std::vector<char> pj = save(s); s.set("Action", .5f); s.settle(60);
      Synth q; q.e->dispatcher(q.e, effSetChunk, 0, (VstIntPtr)pj.size(), (void *)pj.data(), 0); q.settle(1500); CHECK(q.text(q.par("Action")) == "SAVE", "a project pressed SAVE by itself"); }
    // the sample goes: the settings stay, and another sample can be picked
    remove((card + "/Samples/Drums/Snares/Gone Soon.wav").c_str());
    { Synth s; slot(s, 3); press(s, "LOAD"); std::vector<std::string> now = all(s); CHECK(s.text(s.par("Sample")) == "MISSING", "missing: %s", shown(s).c_str());
      const std::string d = differ(was, now); CHECK(d.find("Sample=") == 0 && d.find("; ") == d.size() - 2, "with the sample missing: %s", d.c_str());
      CHECK(s.find("Sample", "Snare A") && peak(s.run(.5, {{0, 0x90, 60, 127}})) > .02f, "another sample in its place");
      now = all(s); const std::string d2 = differ(was, now); CHECK(d2.find("Sample=") == 0 && d2.find("; ") == d2.size() - 2, "after picking another: %s", d2.c_str());
      // a damaged file is an empty slot
      CHECK(system(("head -c 300 '" + own + "/Preset 4.preset' > '" + own + "/Preset 5.preset'; head -c 5000 /dev/urandom > '" + own + "/Preset 6.preset'").c_str()) == 0, "head"); s.set("Action", .5f); s.settle(60);
      for (int k : {5, 6}) { slot(s, k); CHECK(press(s, "LOAD") == "EMPTY", "damaged file %d", k); } }
    printf("   saved, restarted, missing sample, damaged file, by hand: done\n");
  }

  // 9) Resampling.
  if (!card.empty()) {
    auto txt = [](Synth &s, const char *n) { return s.text(s.par(n)); };
    const std::string dir = card + "/RESAMPLES";
    auto wav = [&](const char *n) { std::vector<int16_t> d; if (FILE *f = fopen((dir + "/" + n).c_str(), "rb")) { char h[44]; if (fread(h, 1, 44, f) == 44) { int16_t b[2]; while (fread(b, 4, 1, f) == 1) { d.push_back(b[0]); d.push_back(b[1]); } } fclose(f); } return d; };
    auto match = [](const Buf &o, const std::vector<int16_t> &w) { double d = 0; for (size_t i = 0; i + 200 < w.size(); ++i) d = std::max(d, (double)fabsf(o[i] - w[i] / 32767.f)); return d; };
    auto arm = [&](Synth &s, const char *len) { s.pick("Length", len); s.set("Record", 1); s.settle(60); CHECK(txt(s, "Record") == "REC", "armed at a touch"); s.settle(900); CHECK(txt(s, "Record") == "ARMED", "arm: %s", txt(s, "Record").c_str()); };
    g_time.tempo = 174; const size_t bar = (size_t)lrint(240. / 174 * SR);
    { Synth s; stretch(s, 200); arm(s, "1 BAR"); const Buf pre = s.run(.3); CHECK(peak(pre) == 0.f, "quiet"); const Buf o = s.run(3, {{0, 0x90, 60, 127}, {.5, 0x90, 60, 90}}); s.settle(300);
      CHECK(txt(s, "Record") == "R01 OK", "done: %s", txt(s, "Record").c_str()); const auto w = wav("R01 Test Break 174.wav"); CHECK(w.size() == bar * 2, "1 BAR is %zu frames, not %zu", w.size() / 2, bar); CHECK(match(o, w) < 1e-4, "the WAV differs by %g", match(o, w)); CHECK(w.size() > 2 && abs(w.back()) < 40, "ends at %d", w.back());
      CHECK(txt(s, "Sample") == "Test B..174" || txt(s, "Place") == "MY WAVS", "STAY"); s.settle(3600); CHECK(s.find("Place", "RESAMPLES"), "RESAMPLES in Place"); CHECK(s.find("Sample", "R01 Tes..74"), "listed as %s", txt(s, "Sample").c_str());
      s.set("Record", 0); s.settle(60); CHECK(txt(s, "Record") == "-", "back: %s", txt(s, "Record").c_str());
      // a note to its end, then straight in
      s.set("Then", 1); stretch(s, 100); s.set("End", .1f); arm(s, "NOTE"); const Buf q = s.run(4, {{0, 0x90, 60, 127}}); s.settle(900); CHECK(txt(s, "Record") == "R02 OK", "note: %s", txt(s, "Record").c_str());
      const auto v = wav("R02 R Test Break.wav"); double end = 0; for (size_t i = 0; i < q.size(); ++i) if (q[i] != 0) end = i / 2; CHECK(v.size() > 4000 && fabs(v.size() / 2. - end) < 3000 && match(q, v) < 1e-4, "NOTE: %zu frames, the sound has %.0f", v.size() / 2, end); CHECK(txt(s, "Sample").substr(0, 3) == "R02", "LOAD IT: %s", txt(s, "Sample").c_str()); CHECK(peak(s.run(.3, {{0, 0x90, 60, 127}})) > .02f, "it plays"); }
    { Synth s; arm(s, "8 BARS"); s.set("Record", 0); s.settle(60); s.run(.2, {{0, 0x90, 60, 127}}); s.settle(100); CHECK(txt(s, "Record") == "-", "disarmed: %s", txt(s, "Record").c_str());
      arm(s, "8 BARS"); s.run(1.5, {{0, 0x90, 60, 127}}); s.settle(40); CHECK(txt(s, "Record") == "1 s", "counting: %s", txt(s, "Record").c_str()); s.set("Record", 0); s.settle(300); CHECK(txt(s, "Record") == "R03 OK", "stopped early: %s", txt(s, "Record").c_str()); const auto w = wav("R03 Test Break 174.wav"); CHECK(w.size() / 2 > 1.5 * SR && w.size() / 2 < 2.5 * SR, "%zu frames", w.size() / 2);
      s.pick("Length", "2 BARS"); arm(s, "2 BARS"); s.run(.3, {{0, 0x90, 60, 127}}); }  // closed while recording
    { Synth a; a.set("Record", 1); a.run(.02); void *c = nullptr; const VstIntPtr n = a.e->dispatcher(a.e, effGetChunk, 0, 0, &c, 0); const std::vector<char> pj((char *)c, (char *)c + n); Synth s; s.e->dispatcher(s.e, effSetChunk, 0, n, (void *)pj.data(), 0); s.settle(1500); CHECK(txt(s, "Record") == "REC", "a project armed by itself: %s", txt(s, "Record").c_str()); }
    { Synth s; arm(s, "1 BAR"); CHECK(system(("rm -rf '" + dir + "'; touch '" + dir + "'").c_str()) == 0, "rm"); s.run(2, {{0, 0x90, 60, 127}}); s.settle(300); CHECK(txt(s, "Record") == "FAILED", "nowhere to save: %s", txt(s, "Record").c_str()); remove(dir.c_str()); }
    printf("9) Resampling: same as heard, exact bars, note, early stop, load it: done\n");
  }

  // 6) Text, stereo, CPU.
  { Synth s; for (int p = 0; p < s.e->numParams; ++p) { CHECK(s.name(p).size() <= 9, "name"); for (int i = 0; i <= 200; ++i) { s.e->setParameter(s.e, p, i / 200.f); if (p >= 3 && p <= 5) { if (i % 10) continue; s.settle(40); } const std::string t = s.text(p); CHECK(!t.empty() && t.size() <= (p >= 3 && p <= 5 ? 11u : p == s.par("Slot") ? 14u : 8u), "%s: %s", s.name(p).c_str(), t.c_str()); } } }
  { Synth s; s.pick("Voices", "POLY"); norm(s, "Key Track", 1); stretch(s, 800); s.set("LFO Amt", .9f); s.set("Str Amt", .7f); s.set("Cyc Amt", .7f); s.set("Pit Amt", .7f); s.run(.02);
    const auto a = std::chrono::steady_clock::now(); s.run(5, {{0, 0x90, 48, 127}, {0, 0x90, 55, 127}, {0, 0x90, 63, 127}, {0, 0x90, 67, 127}});
    printf("6) CPU, 4 notes at different pitches: %.2f %% of real time on this machine\n", std::chrono::duration<double>(std::chrono::steady_clock::now() - a).count() / 5 * 100); }

  if (!outDir.empty()) { struct { const char *n; float st; int pi; } d[] = {{"sampler_50pct", 50, 0}, {"sampler_200pct", 200, 0}, {"sampler_400pct_down7", 400, -7}};
    for (auto &x : d) { Synth s; stretch(s, x.st); s.set("Pitch", (x.pi + 24) / 48.f); s.run(.02); writeWav(outDir + "/" + x.n + ".wav", s.run(6, {{0, 0x90, 60, 110}})); } }
  printf("\n%d checks passed, %d failed\n", g_pass, g_fail);
  return g_fail ? 1 : 0;
}
