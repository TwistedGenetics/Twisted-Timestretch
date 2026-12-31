/*
    The Akaizer engine, run live on incoming audio.

    This is the same stretch as akaizer::stretch() / repitch() in Akaizer.cpp,
    worked out one output word at a time instead of a whole file at a time:
    the same grain (half-sine, CycleLength * 2 * Channels words), the same hops,
    the same rounding (it calls roundHalfEven and linkedFrequency), the same
    16-bit clip, quirks included. Tests check it sample for sample against
    akaizer::render().

    A capture can also be a whole loaded sample (view, recording = false); then
    Stretch may be anything, faster than the original included.

    Live, it works because with Stretch >= 100 % the input hop is never longer than
    the output hop, so grain k only ever needs input that has already arrived.
    (Repitching up reads ahead, so there the start waits a few ms.)

    Plain C++, no allocation after prepare(). Interleaved stereo, 16-bit.
*/
#pragma once

#include "Akaizer.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <vector>

namespace akaizer
{
    /** One captured window of audio. */
    struct Capture
    {
        std::vector<int16_t> data;      // interleaved stereo
        const int16_t* view = nullptr;  // or audio held elsewhere (a loaded sample)
        const int16_t* words() const noexcept { return view != nullptr ? view : data.data(); }
        long long frames = 0;           // written so far
        long long window = 0;           // capture length asked for
        bool recording = false;

        void push (int16_t l, int16_t r) noexcept
        {
            if (! recording) return;
            data[(size_t) (frames * 2)] = l;
            data[(size_t) (frames * 2 + 1)] = r;
            if ((size_t) (++frames * 2 + 1) >= data.size()) recording = false;
        }
    };

    class LiveStretch
    {
    public:
        static constexpr int kCh = 2;
        static constexpr int kMaxCycle = 2000;
        static constexpr int kMaxGrains = 8;

        void reset() noexcept
        {
            for (auto& g : grains) g.cap = nullptr;
            cap = nullptr;
            outWord = 0; nextGrain = 0; inWord = 0; started = false;
        }

        /** Start stretching a capture. Grains already sounding ring out under it. */
        void start (const Capture* c) noexcept
        {
            cap = c; nextGrain = outWord; inWord = 0; started = false; ended = false;
            ratio = -1.0;
        }
        void stop() noexcept        { cap = nullptr; }
        bool playing() const noexcept { return cap != nullptr && ! ended; }
        bool sounding() const noexcept
        {
            for (auto& g : grains) if (g.cap != nullptr) return true;
            return playing();
        }
        /** Is this capture still being read? */
        bool uses (const Capture* c) const noexcept
        {
            for (auto& g : grains) if (g.cap == c) return true;
            return false;
        }
        /** True until the first grain has begun (repitching up reads ahead). */
        bool waiting() const noexcept { return cap != nullptr && ! started; }
        /** Input finished: the capture will get no longer than this many frames. */
        void setEnd (long long f) noexcept { endFrames = f; }

        /** Next stereo output frame. available = frames recorded so far, this one included. */
        void next (const Settings& s, double semitones, double sampleRate, bool loop,
                   int16_t& l, int16_t& r) noexcept
        {
            l = word (s, semitones, sampleRate, loop);
            r = word (s, semitones, sampleRate, loop);
        }

    private:
        struct Grain
        {
            const Capture* cap = nullptr;
            long long in = 0;           // first input word (in the repitched domain)
            long long j = 0, L = 0;
            double ratio = 1.0;
        };

        static int16_t sample (const Capture& c, long long w, double ratio) noexcept
        {
            const long long last = c.frames - 1;
            if (last < 0) return 0;
            if (ratio == 1.0)
                return w / kCh > last ? 0 : c.words()[(size_t) w];

            // repitch(): 4-point Hermite, rounded to 16-bit
            const int ch = (int) (w % kCh);
            const double pos = (double) (w / kCh) * ratio;
            const auto i0 = (long long) std::floor (pos);
            if (i0 > last) return 0;
            const double t = pos - (double) i0;
            auto at = [&] (long long f) -> double
            { return (double) c.words()[(size_t) (std::clamp<long long> (f, 0, last) * kCh + ch)]; };
            const double xm1 = at (i0 - 1), x0 = at (i0), x1 = at (i0 + 1), x2 = at (i0 + 2);
            const double c1 = 0.5 * (x1 - xm1);
            const double c2 = xm1 - 2.5 * x0 + 2.0 * x1 - 0.5 * x2;
            const double c3 = 0.5 * (x2 - xm1) + 1.5 * (x0 - x1);
            const double v = ((c3 * t + c2) * t + c1) * t + x0;
            return (int16_t) std::clamp (std::round (v), -32768.0, 32767.0);
        }

        void launch (const Settings& s, double semitones, double sampleRate, bool loop) noexcept
        {
            // the sizes akaizer::render() works out for a file of this length
            const double newRatio = std::abs (semitones) < 1.0e-9 ? 1.0 : std::pow (2.0, semitones / 12.0);
            const long long nWords = cap->window * kCh;
            long long nIn = nWords;
            double percent = s.stretchPercent;
            if (newRatio != 1.0)
            {
                nIn = std::max<long long> (1, (long long) std::llround ((double) cap->window / newRatio)) * kCh;
                percent = s.stretchPercent * ((double) nWords / (double) nIn);
            }
            const long long nOut = roundHalfEven ((double) nIn * (percent / 100.0));
            const long long L = (long long) s.cycleLength * 2 * kCh;
            const long long C = std::max<long long> (1, roundHalfEven ((double) kCh * sampleRate / (double) s.cycleFrequency));
            const long long S = roundHalfEven ((double) nIn / ((double) nOut / (double) C));

            if (ratio > 0.0 && newRatio != ratio)       // Pitch moved: keep the place in the sound
                inWord = (long long) ((double) (inWord / kCh) * ratio / newRatio) * kCh + inWord % kCh;
            ratio = newRatio;

            // How far in a grain may start and still only read what has arrived
            // by the time it gets there.
            if (cap->recording)
            {
                double ahead = ((double) (L / kCh)) * std::max (0.0, ratio - 1.0) + (ratio == 1.0 ? 0.0 : 3.0);
                // Near 100 % the rounded input hop can be a hair longer than the
                // output hop: at the start, wait for what that adds up to.
                // (Plus a couple of frames for hops of an odd number of words.)
                if (! started && ratio != 1.0)
                    ahead += 3.0 * std::max (1.0, ratio) + std::max (0.0, (double) S * ratio - (double) C) / kCh * ((double) nWords / (double) C + 1.0);
                const double okFrame = ((double) (cap->frames - 1) - ahead) / ratio;
                if (okFrame < 0.0) { nextGrain = outWord + kCh; return; }   // wait
                const long long okWord = (long long) okFrame * kCh;
                if (inWord > okWord + kCh - 1) inWord = okWord + inWord % kCh;
            }

            const long long endWord = (long long) ((double) std::min (cap->window, endFrames) / ratio) * kCh;
            if (inWord >= endWord)
            {
                if (! loop) { ended = true; return; }
                inWord %= kCh;
            }

            for (auto& g : grains)
                if (g.cap == nullptr)
                {
                    g.cap = cap; g.in = inWord; g.j = 0; g.L = L; g.ratio = ratio;
                    break;
                }
            started = true;
            inWord += S;
            nextGrain = outWord + C;
        }

        int16_t word (const Settings& s, double semitones, double sampleRate, bool loop) noexcept
        {
            constexpr double piVB = 3.141592654;    // as in Akaizer.cpp
            if (cap != nullptr && ! ended && outWord == nextGrain)
                launch (s, semitones, sampleRate, loop);

            // Grains are added in the order they began, as the file version does.
            long long v = 0;
            order (v, piVB);
            ++outWord;
            return (int16_t) v;
        }

        void order (long long& v, double piVB) noexcept
        {
            // oldest first: the grain furthest along
            Grain* live[kMaxGrains]; int n = 0;
            for (auto& g : grains)
                if (g.cap != nullptr)
                {
                    int i = n++;
                    while (i > 0 && live[i - 1]->j < g.j) { live[i] = live[i - 1]; --i; }
                    live[i] = &g;
                }
            for (int i = 0; i < n; ++i)
            {
                Grain& g = *live[i];
                const double win = std::sin ((double) (g.j + 1) * piVB / (double) g.L);
                v = roundHalfEven ((double) sample (*g.cap, g.in + g.j, g.ratio) * win + (double) v);
                if (v > 32767) v = 32767; else if (v < -32768) v = -32768;
                if (++g.j >= g.L) g.cap = nullptr;
            }
        }

        Grain grains[kMaxGrains];
        const Capture* cap = nullptr;
        long long outWord = 0, nextGrain = 0, inWord = 0, endFrames = 0;
        double ratio = -1.0;
        bool started = false, ended = false;
    };
}
