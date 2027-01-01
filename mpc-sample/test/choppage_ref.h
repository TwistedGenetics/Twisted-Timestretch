// The sound to match: Choppage's own AkaiGrains, included from the Choppage
// repo, driven the way its slice STRETCH and AKAIZE pad drive it.
#pragma once
#include "choppage/AkaiGrains.h"
#include <vector>

// in/out: interleaved stereo floats. outFrames to render. inTime: AKAIZE MODE IN TIME.
inline std::vector<float> choppage(const std::vector<float> &in, int cycle, double stretch, double pitch, size_t outFrames, bool inTime = false) {
  const long long n = (long long)in.size() / 2;
  bc::AkaiGrains g;
  g.setup(cycle, std::max(20.0, std::nearbyint(41000.0 / cycle)), 44100.0);
  g.reset();
  std::vector<float> out(outFrames * 2);
  double head = 0;
  for (size_t i = 0; i < outFrames; ++i) {
    if (inTime) g.tickInTime(head, stretch);
    else if (head < (double)n) g.tick(head);
    for (int ch = 0; ch < 2; ++ch)
      out[i * 2 + (size_t)ch] = g.sample([&](double p) {
        const auto k = (long long)p;
        if (k < 0 || k >= n) return 0.f;
        const float a = in[(size_t)(k * 2 + ch)], b = k + 1 < n ? in[(size_t)(k * 2 + 2 + ch)] : a;
        return a + (b - a) * (float)(p - (double)k);
      });
    head += inTime ? 1.0 : 1.0 / stretch;
    g.advance(pitch);
  }
  return out;
}
// How far apart, in dB below the reference (-300: identical).
inline double apart(const std::vector<float> &a, const std::vector<float> &ref, size_t frames, float gain = 1.f) {
  double d = 0, r = 1e-20;
  for (size_t i = 0; i < frames * 2; ++i) { const double e = a[i] / gain - ref[i]; d += e * e; r += (double)ref[i] * ref[i]; }
  return 10 * std::log10(d / r + 1e-30);
}
