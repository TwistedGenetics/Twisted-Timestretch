// The live engine against the original one (Akaizer.cpp), sample for sample.
#include "../../Source/Engine/AkaizerLive.h"
#include <cstdio>
using namespace akaizer;
int main()
{
    int bad = 0; const double sr = 44100;
    unsigned rng = 1; auto rnd = [&] { rng = rng * 1664525u + 1013904223u; return (int) (rng >> 16) - 32768; };
    const long long N = 60000, extra = 9000;
    std::vector<int16_t> in ((size_t) ((N + extra) * 2));
    for (size_t i = 0; i < in.size(); ++i)
        in[i] = (int16_t) ((i % 22050 < 9000 ? rnd() / 3 : 0) + 9000 * std::sin (i * 0.013));
    for (int cyc : {20, 51, 137, 400, 800, 1250, 2000}) for (double st : {100., 125., 200., 333., 800.}) for (double semi : {0., -12., -5., 3., 12.})
    {
        Settings s; s.stretchPercent = st; s.cycleLength = cyc; s.cycleFrequency = linkedFrequency (cyc);
        const auto ref = render (in.data(), (size_t) (N * 2), 2, sr, s, semi);
        Capture c; c.data.resize (in.size()); c.window = N; c.recording = true;
        LiveStretch e; e.reset(); e.start (&c); e.setEnd (N);
        // compare up to where the file version meets the end of its input
        const double rat = std::pow (2.0, semi / 12.0);
        const double nInP = N * 2 / rat;    // input words after repitching
        const long long check = std::min ((long long) ref.samples.size() - ref.grainWords, (long long) ((nInP - (double) ref.grainWords - 8) / (double) ref.inHopWords - 1) * ref.outHopWords);
        long long skip = -1, diff = 0, at = -1, o = 0;
        for (long long f = 0; o < check; ++f)
        {
            if (c.recording) { c.push (in[(size_t) (f * 2)], in[(size_t) (f * 2 + 1)]); }
            int16_t l, r; e.next (s, semi, sr, false, l, r);
            if (skip < 0) { if (e.waiting()) continue; skip = f; }
            for (int16_t x : {l, r}) { if (o < check && x != ref.samples[(size_t) o]) { ++diff; if (at < 0) at = o; } ++o; }
        }
        if (diff) { ++bad; printf ("FAIL cycle %d stretch %g pitch %g: %lld of %lld differ, first at %lld (start wait %lld)\n", cyc, st, semi, diff, check, at, skip); }
        else if (cyc == 800) printf ("ok   cycle %d stretch %g%% pitch %+g: %lld words identical, start wait %.1f ms\n", cyc, st, semi, check, skip / sr * 1000);
    }
    // A loaded sample (the instrument): faster than the original too, to the very end.
    for (int cyc : {20, 137, 800, 2000}) for (double st : {25., 60., 100., 175., 2000.}) for (double semi : {0., -7., 5.})
    {
        Settings s; s.stretchPercent = st; s.cycleLength = cyc; s.cycleFrequency = linkedFrequency (cyc);
        const auto ref = render (in.data(), (size_t) (N * 2), 2, sr, s, semi);
        Capture c; c.view = in.data(); c.frames = c.window = N;
        LiveStretch e; e.reset(); e.start (&c); e.setEnd (N);
        const long long check = std::min ((long long) ref.samples.size() - ref.grainWords,
            (long long) ((N * 2 / std::pow (2.0, semi / 12.0) - (double) ref.grainWords - 8) / (double) ref.inHopWords - 1) * ref.outHopWords);
        long long diff = 0;
        for (long long o = 0; o + 1 < check; o += 2)
        { int16_t l, r; e.next (s, semi, sr, false, l, r); diff += l != ref.samples[(size_t) o]; diff += r != ref.samples[(size_t) (o + 1)]; }
        if (diff || check < 1000) { ++bad; printf ("FAIL whole sample: cycle %d stretch %g pitch %g: %lld of %lld differ\n", cyc, st, semi, diff, check); }
    }
    printf (bad ? "%d FAILED\n" : "live engine: all identical to the original\n", bad);
    return bad != 0;
}
