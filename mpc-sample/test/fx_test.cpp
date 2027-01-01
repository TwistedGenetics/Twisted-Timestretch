// Tests the built timestretch effect through its real VST2 entry point, the way
// the MPC calls it (in place, 44.1 kHz).   ./fx_test <plugin .so> [outdir]
// The stretch itself is checked against Choppage's own code (choppage_ref.h).

#include <dlfcn.h>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <string>
#include <vector>

#include "choppage_ref.h"
#include "mpc_vst2_abi.h"

static const float SR = 44100.f;
enum { Stretch, Cycle, Mix, Pitch, Capture, Freeze };
static int g_fail = 0, g_pass = 0;
#define CHECK(ok, ...) do { if (ok) ++g_pass; else { ++g_fail; printf("FAIL  "); printf(__VA_ARGS__); printf("\n"); } } while (0)

static VstTimeInfo g_time;
static VstIntPtr host(AEffect *, VstInt32 op, VstInt32, VstIntPtr, void *, float) {
  if (op == audioMasterVersion) return 2400;
  if (op == audioMasterGetTime) return (VstIntPtr)&g_time;
  return 0;
}

typedef AEffect *(*Entry)(audioMasterCallback);
static Entry g_entry;

struct Fx {
  AEffect *e;
  Fx() {
    e = g_entry(host);
    e->dispatcher(e, effOpen, 0, 0, nullptr, 0);
    e->dispatcher(e, effSetSampleRate, 0, 0, nullptr, SR);
    e->dispatcher(e, effSetBlockSize, 0, 512, nullptr, 0);
  }
  ~Fx() { e->dispatcher(e, effClose, 0, 0, nullptr, 0); }
  void resume() { e->dispatcher(e, effMainsChanged, 0, 1, nullptr, 0); }
  void suspend() { e->dispatcher(e, effMainsChanged, 0, 0, nullptr, 0); }
  void set(int p, float v) { e->setParameter(e, p, v); }
  // plain values -> the 0..1 the host sends
  void stretch(float pct) { set(Stretch, logf(pct / 100.f) / logf(8.f)); }
  void cycle(float n) { set(Cycle, logf(n / 20.f) / logf(100.f)); }
  void pitch(int st) { set(Pitch, (st + 12) / 24.f); }
  void capture(int i) { set(Capture, i / 8.f); }
  std::string text(int p) { char b[64] = {}; e->dispatcher(e, effGetParamDisplay, p, 0, b, 0); return b; }
};

typedef std::vector<float> Buf;  // interleaved stereo
// Runs `in` through the plugin; `knob` is called before every block with the time in s.
static Buf run(Fx &fx, const Buf &in, int block, std::function<void(float)> knob = nullptr) {
  Buf out(in.size());
  std::vector<float> l(block), r(block);
  const int N = (int)in.size() / 2;
  for (int p = 0; p < N; p += block) {
    const int n = std::min(block, N - p);
    if (knob) knob(p / SR);
    for (int i = 0; i < n; ++i) { l[i] = in[2 * (p + i)]; r[i] = in[2 * (p + i) + 1]; }
    float *b[2] = {l.data(), r.data()};
    fx.e->processReplacing(fx.e, b, b, n);
    for (int i = 0; i < n; ++i) { out[2 * (p + i)] = l[i]; out[2 * (p + i) + 1] = r[i]; }
  }
  return out;
}

static uint32_t g_rng = 1;
static float rnd() { g_rng = g_rng * 1664525u + 1013904223u; return (int32_t)g_rng / 2147483648.f; }
static Buf silence(float s) { return Buf((size_t)(s * SR) * 2, 0.f); }
static Buf noise(float s, float amp) { Buf b = silence(s); for (float &x : b) x = amp * rnd(); return b; }
static Buf chord(float s, float amp) {
  Buf b = silence(s);
  const float f[3] = {110.f, 164.8f, 220.f};
  for (size_t i = 0; i < b.size() / 2; ++i) {
    float v = 0;
    for (float h : f) v += sinf(6.2831853f * fmodf(h * i / SR, 1.f));
    b[2 * i] = b[2 * i + 1] = amp / 3 * v * std::min(1.f, i / (0.05f * SR));
  }
  return b;
}
static void append(Buf &a, const Buf &b) { a.insert(a.end(), b.begin(), b.end()); }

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

int main(int argc, char **argv) {
  if (argc < 2) return 2;
  void *lib = dlopen(argv[1], RTLD_NOW);
  if (!lib) { printf("%s\n", dlerror()); return 2; }
  g_entry = (Entry)dlsym(lib, "VSTPluginMain");
  const std::string outDir = argc > 2 ? argv[2] : "";
  g_time.tempo = 174.0;
  g_time.timeSigNumerator = g_time.timeSigDenominator = 4;
  g_time.flags = kVstTempoValid | kVstTimeSigValid;

  // 0) The same sound as Choppage, left and right different.
  {
    Buf in = silence(2.f);
    for (size_t i = 0; i < in.size() / 2; ++i) {
      const float t = (i % 9000) / SR, u = ((i + 4500) % 9000) / SR;
      in[2 * i] = .7f * (.5f * rnd() + .5f * sinf(1194.f * t)) * expf(-t * 14.f) + .02f * rnd();
      in[2 * i + 1] = .4f * rnd() * expf(-u * 30.f) + .1f * sinf(6.2831853f * fmodf(330.f * i / SR, 1.f));
    }
    in[0] = in[1] = .1f;  // heard from the first sample
    double worst = -300, worstIn = -300;
    for (float st : {100.f, 150.f, 200.f, 300.f, 400.f, 800.f}) for (float cy : {100.f, 250.f, 800.f, 1500.f}) for (int pi : {0, -5}) {
      const double pitch = pow(2, pi / 12.0);
      Fx fx; fx.stretch(st); fx.cycle(cy); fx.pitch(pi); fx.capture(7); fx.resume();
      const double a = apart(run(fx, in, 128), choppage(in, (int)cy, st / 100, pitch, in.size() / 2), in.size() / 2);
      Fx ft; ft.stretch(st); ft.cycle(cy); ft.pitch(pi); ft.capture(8); ft.resume();
      const double b = apart(run(ft, in, 128), choppage(in, (int)cy, st / 100, pitch, in.size() / 2, true), in.size() / 2);
      worst = std::max(worst, a); worstIn = std::max(worstIn, b);
      CHECK(a < -80, "STRETCH %.0f%% cycle %.0f pitch %d: %.1f dB from Choppage", st, cy, pi, a);
      CHECK(b < -80, "IN TIME %.0f%% cycle %.0f pitch %d: %.1f dB from Choppage", st, cy, pi, b);
    }
    printf("\n0) Against Choppage's own code: STRETCH within %.0f dB, IN TIME within %.0f dB\n", worst, worstIn);
    // hard left stays hard left
    Buf left = noise(1.f, .5f); for (size_t i = 1; i < left.size(); i += 2) left[i] = 0;
    for (float st : {150.f, 200.f, 300.f, 400.f}) for (int ca : {4, 6, 8}) {
      Fx fx; fx.stretch(st); fx.capture(ca); fx.resume(); const Buf o = run(fx, left, 128);
      float r = 0; for (size_t i = 1; i < o.size(); i += 2) r = std::max(r, fabsf(o[i]));
      CHECK(r == 0.f, "left leaks into right at %.0f%% (%.3f)", st, r);
    }
  }

  // 1) How long a 0.5 s sound lasts once stretched (Capture 1 bar at 174 = 1.38 s).
  printf("\n1) A 0.5 s sound, wet only: how long it plays\n");
  for (float st : {100.f, 200.f, 400.f, 800.f}) {
    Fx fx; fx.stretch(st); fx.resume();
    Buf in = silence(0.2f); append(in, noise(0.5f, 0.3f)); append(in, silence(8.f));
    Buf o = run(fx, in, 128);
    size_t last = 0;
    for (size_t i = 0; i < o.size() / 2; ++i) if (fabsf(o[2 * i]) > 0.003f) last = i;
    const float len = last / SR - 0.2f, want = 0.5f * st / 100.f;
    printf("   %4.0f%%: %.2f s (expected %.2f)\n", st, len, want);
    CHECK(fabsf(len - want) < 0.06f * st / 100.f + 0.03f, "stretch %.0f%% lasts %.2f s, expected %.2f", st, len, want);
    CHECK(peak(o, 0, 0.19f) == 0.f, "sound before the input");
  }

  // 1b) HIT: play a snare, get the whole stretched snare, then silence.
  {
    const float hz2 = 6.2831853f;
    auto snare = [&](Buf &b, float at, float amp) {
      for (int n = 0; n < (int)(.35f * SR); ++n) {
        const float t = n / SR, v = amp * (.6f * rnd() + .4f * sinf(hz2 * 190.f * t)) * expf(-t * 18.f);
        const size_t i = ((size_t)(at * SR) + n) * 2; if (i + 1 < b.size()) { b[i] += v; b[i + 1] += v; }
      }
    };
    auto endOf = [](const Buf &o, float from, float to) { size_t k = 0; for (size_t i = (size_t)(from * SR); i < o.size() / 2 && i < to * SR; ++i) if (fabsf(o[2 * i]) > .002f) k = i; return k / SR; };
    printf("\n1b) HIT: one 0.3 s snare\n");
    Buf one = silence(10.f); snare(one, .5f, .8f);
    const float dry = endOf(one, 0, 10) - .5f;
    for (float st : {200.f, 400.f, 800.f}) {
      Fx fx; fx.stretch(st); fx.resume();
      const float len = endOf(run(fx, one, 128), 0, 10) - .5f;
      printf("   %3.0f%%: a %.2f s snare comes out %.2f s long\n", st, dry, len);
      CHECK(fabsf(len - dry * st / 100) < .06f * st / 100 + .03f, "HIT %.0f%%: %.2f s", st, len);
    }
    // Four snares close together, still ringing into each other: each restarts.
    Buf four = silence(4.f); for (int i = 0; i < 4; ++i) snare(four, .5f + i * .172f, .8f);
    Fx fx; fx.stretch(400.f); fx.resume(); const Buf o = run(fx, four, 128);
    for (int i = 0; i < 4; ++i) { const float t = .5f + i * .172f, a = rmsDb(o, t + .002f, t + .03f); CHECK(a > -20.f, "snare %d doesn't start on time (%.1f dB)", i + 1, a); }
    const float end = endOf(o, 0, 4) - (.5f + 3 * .172f); CHECK(fabsf(end - dry * 4) < .3f, "last snare %.2f s", end);
    // One snare must stay one capture (its own noise mustn't restart it), at any level.
    for (int seed = 1; seed <= 20; ++seed) for (float amp : {.1f, .9f}) {
      g_rng = seed * 7331; Buf b = silence(5.f); snare(b, .5f, amp);
      Fx f; f.stretch(400.f); f.resume(); Fx p; p.stretch(400.f); p.capture(7); p.resume();
      CHECK(run(f, b, 128) == run(p, b, 128), "a single snare restarted itself (seed %d, level %.1f)", seed, amp);
    }
  }

  // 2) Extremes: every corner, loud input, odd block sizes. Bounded, finite.
  float worst = 0;
  for (float st : {100.f, 800.f}) for (float cy : {20.f, 2000.f}) for (int pi : {-12, 0, 12})
    for (int ca : {0, 5, 6, 7, 8}) for (int fr : {0, 1}) for (int block : {32, 37, 512}) {
      Fx fx; fx.stretch(st); fx.cycle(cy); fx.pitch(pi); fx.capture(ca); fx.set(Freeze, fr); fx.resume();
      Buf in = noise(3.f, 1.5f); append(in, silence(1.f)); append(in, noise(0.3f, 1.f)); append(in, silence(2.f));
      Buf o = run(fx, in, block);
      CHECK(finite(o), "not finite");
      const float p = peak(o); worst = std::max(worst, p);
      CHECK(p <= 1.001f, "peak %.2f", p);
    }
  for (double bpm : {0.0, 20.5, 40.0, 60.0, 300.0, 399.0, 5000.0}) for (int ca = 0; ca < 9; ++ca) {
    g_time.tempo = bpm;
    Fx fx; fx.capture(ca); fx.stretch(800.f); fx.pitch(12); fx.cycle(2000.f); fx.resume();
    Buf o = run(fx, noise(4.f, 1.f), 128);
    CHECK(finite(o) && peak(o) <= 1.001f, "tempo %.1f capture %d", bpm, ca);
  }
  g_time.tempo = 174.0;
  printf("\n2) Extremes: worst wet peak %.2f with input over full scale\n", worst);

  // 3) Random knob twisting.
  for (int seed = 1; seed <= 8; ++seed) {
    g_rng = seed * 7919;
    Fx fx; fx.resume();
    int n = 0;
    Buf o = run(fx, noise(30.f, 1.f), seed % 2 ? 37 : 256, [&](float) {
      if (++n % 9 == 0) fx.set((int)((rnd() + 1) * 2.999f), (rnd() + 1) * .5f);
      if (n % 300 == 0) g_time.tempo = 60 + 140 * (rnd() + 1) * .5f;
    });
    CHECK(finite(o) && peak(o) <= 1.5f, "random knobs: peak %.2f", peak(o));
  }
  g_time.tempo = 174.0;

  // 4) Clicks: a smooth low chord, energy above 4 kHz while things move.
  printf("\n4) Energy above 4 kHz on a smooth low chord (dB peak; chord is about -10)\n");
  auto test = [&](std::function<void(Fx &)> setup, std::function<void(Fx &, float)> move) {
    Fx fx; setup(fx); fx.resume();
    return db(clickPeak(run(fx, chord(8.f, 0.3f), 128, [&](float t) { if (t > 2.f) move(fx, t); }), 1.9f, 7.9f));
  };
  auto none = [](Fx &) {};
  auto tri = [](float t) { const float p = fmodf(t, 2.f); return p < 1.f ? p : 2.f - p; };
  struct { const char *n; float v; } rows[] = {
      {"nothing moving", test(none, [](Fx &, float) {})},
      {"captures changing over (1/16)", test([](Fx &f) { f.capture(0); }, [](Fx &, float) {})},
      {"Stretch swept", test(none, [&](Fx &f, float t) { f.set(Stretch, tri(t)); })},
      {"Cycle 400-2000 swept", test(none, [&](Fx &f, float t) { f.cycle(400.f + 1600.f * tri(t)); })},
      {"Pitch stepped", test(none, [&](Fx &f, float t) { f.pitch((int)(24 * tri(t)) - 12); })},
      {"Mix swept", test(none, [&](Fx &f, float t) { f.set(Mix, tri(t)); })},
      {"Freeze on and off", test(none, [&](Fx &f, float t) { f.set(Freeze, fmodf(t, 1.f) < .5f ? 1.f : 0.f); })},
      {"IN TIME, still", test([](Fx &f) { f.capture(8); }, [](Fx &, float) {})},
      {"IN TIME, Cycle swept", test([](Fx &f) { f.capture(8); }, [&](Fx &f, float t) { f.cycle(400.f + 1600.f * tri(t)); })},
      {"IN TIME, Freeze on and off", test([](Fx &f) { f.capture(8); }, [&](Fx &f, float t) { f.set(Freeze, fmodf(t, 1.f) < .5f ? 1.f : 0.f); })},
      {"Capture changed", test(none, [&](Fx &f, float t) { f.capture((int)(t * 3) % 9); })},
  };
  for (auto &r : rows) { printf("   %-32s %6.1f\n", r.n, r.v); CHECK(r.v < -50.f, "%s: %.1f dB", r.n, r.v); }

  // 5) Freeze keeps going in silence, stops when let go; restart is silent.
  {
    Fx fx; fx.capture(3); fx.resume();
    Buf in = noise(2.f, .3f); append(in, silence(20.f));
    Buf o = run(fx, in, 128, [&](float t) { fx.set(Freeze, t > 1.f && t < 15.f ? 1.f : 0.f); });
    printf("\n5) Freeze: %.1f dB after 2 s of silence, %.1f dB after 12 s, %.1f dB once let go\n",
           rmsDb(o, 3.5f, 4.5f), rmsDb(o, 13.f, 14.f), rmsDb(o, 16.f, 17.f));
    CHECK(rmsDb(o, 13.f, 14.f) > rmsDb(o, 3.5f, 4.5f) - 3.f, "freeze fades");
    CHECK(rmsDb(o, 16.f, 17.f) < -100.f, "freeze doesn't stop");
    fx.set(Freeze, 0); run(fx, noise(1.f, .5f), 128); fx.suspend(); fx.resume();
    CHECK(peak(run(fx, silence(1.f), 128)) == 0.f, "old audio after a restart");
  }

  {
    Fx fx; fx.capture(8); fx.resume(); Buf in = noise(2.f, .3f); append(in, silence(8.f));
    Buf o = run(fx, in, 128, [&](float t) { fx.set(Freeze, t > 1.f && t < 7.f ? 1.f : 0.f); });
    CHECK(rmsDb(o, 6.f, 7.f) > -25.f && rmsDb(o, 7.5f, 9.f) < -100.f, "Freeze IN TIME: %.1f, then %.1f dB", rmsDb(o, 6.f, 7.f), rmsDb(o, 7.5f, 9.f));
  }

  // 6) Mix 0 is exactly dry; the output doesn't depend on the buffer size; NaN in.
  {
    Fx fx; fx.set(Mix, 0.f); fx.resume();
    Buf in = noise(1.f, .5f); CHECK(run(fx, in, 128) == in, "Mix 0 is not dry");
    Buf ref;
    for (int block : {32, 100, 128, 512}) {
      Fx f; f.resume(); g_rng = 42; Buf o = run(f, noise(3.f, .3f), block);
      if (ref.empty()) ref = o;
      CHECK(o == ref, "output differs at block size %d", block);
    }
    Fx b; b.set(Mix, .5f); b.resume(); Buf x = noise(1.f, .3f); x[1000] = NAN; x[2001] = INFINITY;
    CHECK(finite(run(b, x, 128)), "NaN input leaks through");
  }

  // 7) Text fits the small screen.
  { Fx fx; for (int p = 0; p < 6; ++p) for (int i = 0; i <= 200; ++i) { fx.set(p, i / 200.f);
      CHECK(!fx.text(p).empty() && fx.text(p).size() <= 8, "text: %s", fx.text(p).c_str()); } }

  if (!outDir.empty()) {
    // Listening clips: a made-up break (kick, snare, hats) at 174 BPM.
    Buf in = silence(5.6f);
    const float step = 60.f / 174.f / 4.f;
    const char *k = "K.H.S.HKH.K.S.HH";
    for (int i = 0; i < 64; ++i) {
      const char c = k[i % 16]; if (c == '.') continue;
      const size_t at = (size_t)(i * step * SR);
      float hp = 0;
      for (size_t n = 0; n < (size_t)(.16f * SR) && 2 * (at + n) + 1 < in.size(); ++n) {
        const float t = n / SR, w = rnd(); hp += .4f * (w - hp);
        const float v = c == 'K' ? .8f * sinf(6.2831853f * (55.f * t + 6.f * (1.f - expf(-t * 40.f)))) * expf(-t * 18.f)
                      : c == 'S' ? (.4f * w + .3f * sinf(6.2831853f * 190.f * t)) * expf(-t * 22.f)
                                 : .25f * (w - hp) * expf(-t * 60.f);
        in[2 * (at + n)] += v; in[2 * (at + n) + 1] += v;
      }
    }
    writeWav(outDir + "/dry.wav", in);
    append(in, silence(3.f));
    struct { const char *n; float st, cy; int pi, ca; } d[] = {
        {"200pct_1bar", 200, 800, 0, 4}, {"200pct_quarter", 200, 800, 0, 2}, {"400pct_metallic", 400, 250, 0, 4},
        {"150pct_down5", 150, 1000, -5, 4}, {"800pct_long", 800, 1500, 0, 3}, {"300pct_each_hit", 300, 800, 0, 6}, {"in_time_300pct", 300, 800, 0, 8}, {"in_time_400pct_metallic", 400, 250, 0, 8}};
    for (auto &x : d) { Fx fx; fx.stretch(x.st); fx.cycle(x.cy); fx.pitch(x.pi); fx.capture(x.ca); fx.resume();
      writeWav(outDir + "/" + x.n + ".wav", run(fx, in, 128)); }
  }
  printf("\n%d checks passed, %d failed\n", g_pass, g_fail);
  return g_fail ? 1 : 0;
}
