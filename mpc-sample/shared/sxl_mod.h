// sxl_mod.h - modulation for the MPC Sample synths: two LFOs, a drawn LFO of
// up to 32 steps, and six slots of Source -> Destination x Amount.
//
// Each LFO runs one of six ways (Run):
//   FREE      its own speed in Hz, never restarted
//   TRIG      its own speed, restarted by each note
//   ONE SHOT  its own speed, once per note, then holds its end
//   SYNC      in beats, locked to the song position (free-running at the
//             tempo while the song is stopped)
//   SYNC TRG  in beats, restarted by each note
//   SYNC ONE  in beats, once per note
//
// Copyright (c) 2026 TwistedGenetics. BSD-3-Clause, see LICENSE.
#pragma once

#include "mpc_plugin.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <string>
#include <vector>

namespace sxl {

enum Run { kFree = 0, kTrig, kOne, kSync, kSyncTrig, kSyncOne };
inline bool inBeats(int run) { return run >= kSync; }
inline bool perNote(int run) { return run != kFree && run != kSync; }
inline bool oneShot(int run) { return run == kOne || run == kSyncOne; }

enum Shape { kSine = 0, kTri, kSawUp, kSawDown, kSquare, kSampleHold, kWander, kPluck };

struct Division { const char *name; double beats; };
constexpr Division kDivs[] = {
    {"8 BARS", 32}, {"4 BARS", 16}, {"2 BARS", 8}, {"1 BAR", 4}, {"1/2 D", 3}, {"1/2", 2}, {"1/2 T", 4.0 / 3},
    {"1/4 D", 1.5}, {"1/4", 1}, {"1/4 T", 2.0 / 3}, {"1/8 D", .75}, {"1/8", .5}, {"1/8 T", 1.0 / 3},
    {"1/16 D", .375}, {"1/16", .25}, {"1/16 T", 1.0 / 6}, {"1/32", .125}, {"1/64", .0625}};
constexpr int kNumDivs = (int)(sizeof(kDivs) / sizeof(kDivs[0]));
constexpr float kLoHz = 0.02f, kHiHz = 40.f;

// The Rate knob (0..1) means beats or Hz, depending on Run.
inline int divOf(float x) { return std::min(kNumDivs - 1, std::max(0, (int)(x * kNumDivs))); }
inline float hzOf(float x) { return kLoHz * std::pow(kHiHz / kLoHz, x); }
inline float rateAt(float hz) { return std::log(hz / kLoHz) / std::log(kHiHz / kLoHz); }
inline float rateFor(const char *name) {
  for (int i = 0; i < kNumDivs; ++i) if (std::string(name) == kDivs[i].name) return ((float)i + 0.5f) / (float)kNumDivs;
  return 0.5f;
}

inline float noise(uint32_t a, uint32_t b) {  // -1..1, always the same for the same a and b
  uint32_t x = a * 0x9E3779B1u ^ (b + 0x7F4A7C15u) * 0x85EBCA77u;
  x ^= x >> 15; x *= 0x2C1B3C6Du; x ^= x >> 12; x *= 0x297A2D39u; x ^= x >> 15;
  return (float)(int32_t)x * (1.f / 2147483648.f);
}

constexpr int kSteps = 32;

struct Lfo {
  // settings
  int shape = kSine, run = kFree;
  float rate = 0.5f, phase = 0.f;
  // drawn LFO only
  const float *steps = nullptr;
  const float *curve = nullptr;  // 256 points instead: a recorded shape
  int length = 16;
  float smooth = 0.f;
  // state
  double pos = 0.0;  // cycles since it (re)started
  uint32_t seed = 1, id = 1;
  float out = 0.f;

  // A synced LFO keeps to the beat, so SYNC takes no rate modulation.
  void restart() { pos = 0.0; seed = seed * 1664525u + 1013904223u; }

  // Moves on n samples. songBeats: the song position, or < 0 when stopped.
  // faster: a rate multiplier (from the matrix). snap: no smoothing this time.
  void advance(int n, double sampleRate, double bpm, double songBeats, float faster, bool snap) {
    double p;
    uint32_t sd = seed;
    if (run == kSync && songBeats >= 0.0) {
      p = songBeats / kDivs[divOf(rate)].beats;
      pos = p;       // stopping the song carries on from here
      sd = 7u;       // the same random steps every time the song plays
    } else {
      p = pos;
      const double perSec = inBeats(run) ? bpm / 60.0 / kDivs[divOf(rate)].beats : (double)hzOf(rate);
      pos += perSec * (run == kSync ? 1.f : faster) * n / sampleRate;
    }
    p += phase;
    if (oneShot(run)) p = std::min(p, 0.999999);  // Phase starts it part-way
    const double c = std::floor(p);
    const float v = value((float)(p - c), (uint32_t)(int64_t)c, sd);
    // 1.5 ms of rounding: square edges and saw resets don't click
    out = snap ? v : out + (v - out) * (1.f - std::exp(-(float)n / (0.0015f * (float)sampleRate)));
  }

 private:
  float value(float x, uint32_t cycle, uint32_t sd) const {
    if (curve) {
      const float s = x * 256.f;
      const int i = std::min(255, (int)s), j = i < 255 ? i + 1 : (oneShot(run) ? 255 : 0);
      return curve[i] + (curve[j] - curve[i]) * (s - (float)i);
    }
    if (steps) {
      const int len = std::max(2, std::min(kSteps, length));
      const float s = x * (float)len;
      const int i = std::min(len - 1, (int)s);
      const float f = s - (float)i;
      const float a = steps[i], b = oneShot(run) && i == len - 1 ? a : steps[(i + 1) % len];
      // Smooth slides into the next step over the last part of this one
      const float t = smooth > 0.001f ? std::max(0.f, (f - (1.f - smooth)) / smooth) : 0.f;
      return a + (b - a) * t;
    }
    switch (shape) {
      case kTri: return x < 0.25f ? 4.f * x : (x < 0.75f ? 2.f - 4.f * x : 4.f * x - 4.f);
      case kSawUp: return 2.f * x - 1.f;
      case kSawDown: return 1.f - 2.f * x;
      case kSquare: return x < 0.5f ? 1.f : -1.f;
      case kSampleHold: return noise(cycle, sd + id);
      case kWander: {
        const float a = noise(cycle, sd + id), b = noise(cycle + 1u, sd + id);
        return a + (b - a) * x * x * (3.f - 2.f * x);
      }
      case kPluck: return 2.f * std::exp(-5.f * x) - 1.f;
      default: return std::sin(6.2831853f * x);
    }
  }
};

enum Source {
  kSrcOff = 0, kSrcLfo1, kSrcLfo2, kSrcDraw, kSrcFiltEnv, kSrcAmpEnv, kSrcVelocity, kSrcKey, kSrcWheel, kSrcPressure, kSrcRandom,
  kNumSources
};
// 0..1 rather than -1..1
inline bool oneSided(int s) { return s == kSrcFiltEnv || s == kSrcAmpEnv || s == kSrcVelocity || s == kSrcWheel || s == kSrcPressure; }

// Destinations every synth has; its engine's own follow from kDstEngine.
enum Dest { kDstOff = 0, kDstCutoff, kDstReso, kDstPitch, kDstVolume, kDstL1Rate, kDstL2Rate, kDstDrawRate, kDstEngine };
constexpr int kMaxEngineDest = 8;
constexpr int kSlots = 6;

// Parameters, from the synth's modBase() on: 12 pages of 3, then the 32 steps.
enum ModParam {
  kL1Shape = 0, kL1Rate, kL1Run,
  kL2Shape, kL2Rate, kL2Run,
  kL1Phase, kL2Phase, kFadeIn,
  kDStep, kDLevel, kPen,
  kTemplate, kDLength, kDSmooth,
  kDRate, kDRun, kDPhase,
  kSlot0,
  kStep0 = kSlot0 + kSlots * 3,
  kNumModParams = kStep0 + kSteps
};

enum Template { kCustom = 0, kFlat, kRampUp, kRampDown, kTriangle, kSineT, kStairs, kGate, kWub, kGrowl, kZigzag, kRandomT, kNumTemplates, kUser1 = kNumTemplates };

inline void drawTemplate(int t, int len, uint32_t seed, float *out) {  // -100..100
  len = std::max(2, std::min(kSteps, len));
  for (int i = 0; i < kSteps; ++i) {
    const float x = (float)(i % len) / (float)len, last = (float)(i % len) / (float)(len - 1);
    float v = 0.f;
    switch (t) {
      case kRampUp: v = 2.f * last - 1.f; break;
      case kRampDown: v = 1.f - 2.f * last; break;
      case kTriangle: v = 1.f - std::fabs(4.f * x - 2.f); break;
      case kSineT: v = std::sin(6.2831853f * x); break;
      case kStairs: v = 2.f * std::floor(x * 4.f) / 3.f - 1.f; break;
      case kGate: v = (i & 1) ? -1.f : 1.f; break;
      case kWub: { const float h = x * 2.f - std::floor(x * 2.f); v = 2.f * std::pow(std::sin(3.1415927f * h), 1.5f) - 1.f; break; }
      case kGrowl: { static const float g[16] = {-1, .2f, .9f, -.3f, .6f, 1, -.6f, .1f, -1, .7f, -.2f, 1, .3f, -.8f, .8f, -.4f}; v = g[(i % len) % 16]; break; }
      case kZigzag: v = ((i & 1) ? -1.f : 1.f) * (1.f - last); break;
      case kRandomT: v = noise((uint32_t)(i % len), seed); break;
      default: break;
    }
    out[i] = 100.f * std::max(-1.f, std::min(1.f, v));
  }
}

// How a preset sets its modulation. The default is none at all.
struct ModSpec {
  struct L { int shape = kSine; float rate = 0.5f; int run = kFree; };
  L lfo1, lfo2;
  float phase1 = 0, phase2 = 0, fadeMs = 0;
  int shape = kFlat, length = 16;  // the drawn LFO: a Template
  float smooth = 0;
  float drawRate = rateFor("1 BAR");
  int drawRun = kSync;
  float drawPhase = 0;
  struct S { int src = 0, dst = 0; float amt = 0; };
  S slot[kSlots];

  std::vector<float> values() const {  // plain values, in ModParam order
    std::vector<float> v(kNumModParams, 0.f);
    v[kL1Shape] = (float)lfo1.shape; v[kL1Rate] = lfo1.rate; v[kL1Run] = (float)lfo1.run;
    v[kL2Shape] = (float)lfo2.shape; v[kL2Rate] = lfo2.rate; v[kL2Run] = (float)lfo2.run;
    v[kL1Phase] = phase1; v[kL2Phase] = phase2; v[kFadeIn] = fadeMs;
    v[kTemplate] = (float)shape; v[kDLength] = (float)length; v[kDSmooth] = smooth;
    v[kDRate] = drawRate; v[kDRun] = (float)drawRun; v[kDPhase] = drawPhase;
    drawTemplate(shape, length, 1u, &v[kStep0]);
    v[kDStep] = 1.f; v[kDLevel] = v[kStep0]; v[kPen] = 0.f;
    for (int i = 0; i < kSlots; ++i) {
      v[(size_t)(kSlot0 + i * 3)] = (float)slot[i].src;
      v[(size_t)(kSlot0 + i * 3 + 1)] = (float)slot[i].dst;
      v[(size_t)(kSlot0 + i * 3 + 2)] = slot[i].amt;
    }
    return v;
  }
};

}  // namespace sxl
