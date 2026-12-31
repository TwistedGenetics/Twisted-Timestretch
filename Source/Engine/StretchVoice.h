/*
    One stretched sound, played live with Choppage's AkaiGrains: left and right each read their own channel, and the
    level stays where the dry sound was.

    The source is interleaved stereo, float or 16-bit, and may still be recording: with stretch >= 1 a grain only ever
    reads what has already arrived. Pitching up reads ahead, so then the start waits a few ms.

    Plain C++, no allocation.
*/
#pragma once

#include "AkaiGrains.h"

#include <cstdint>

namespace akaizer
{
    /** The Akaizer's own link: grains per second for a cycle length. */
    inline double grainsPerSecond (int cycleLength) noexcept
    { return std::max (20.0, std::nearbyint (41000.0 / (double) std::max (1, cycleLength))); }

    inline float level (float x) noexcept   { return x; }
    inline float level (int16_t x) noexcept { return (float) x * (1.0f / 32768.0f); }

    template <typename Word>
    class StretchVoice
    {
    public:
        void reset() noexcept { grains.reset(); data = nullptr; feeding = false; }

        /** window: frames to stretch. The source may hold more than that: grains then read on past the end. */
        void start (const Word* source, long long window) noexcept
        { data = source; end = window; head = 0.0; begun = false; feeding = true; grains.reset(); }
        /** No more new grains; the ones sounding ring out. */
        void stop() noexcept { feeding = false; }
        void setEnd (long long window) noexcept { end = window; }

        bool playing() const noexcept  { return feeding; }
        bool sounding() const noexcept { return feeding || grains.active(); }

        /** The next frame. frames: how much of the source exists; recording: more is on its way.
            rate: pitch (2 = an octave up); stretch: 2 = twice as long, whatever the pitch. */
        void next (int cycleLength, double stretch, double rate, double sampleRate, long long frames, bool recording,
                   bool loop, float& l, float& r) noexcept
        {
            l = r = 0.0f;
            if (feeding)
            {
                if (cycleLength != cycle || sampleRate != sr)
                {
                    cycle = cycleLength; sr = sampleRate;
                    grains.setup (cycle, grainsPerSecond (cycle), sr);
                }
                bool wait = false;
                if (recording)
                {
                    // as far in as a grain can start and still have its source arrive in time
                    const double ok = (double) (frames - 1) - (rate > 1.0 ? 2.0 * cycle * (rate - 1.0) + 2.0 : 0.0);
                    if (ok < 0.0) wait = ! begun;
                    if (head > ok) head = std::max (0.0, ok);
                }
                if (head >= (double) end)
                {
                    if (loop && end > 0) head = std::fmod (head, (double) end);
                    else feeding = false;
                }
                if (feeding && ! wait)
                {
                    begun = true;
                    grains.tick (head);
                    head += 1.0 / stretch;
                }
            }
            if (! grains.active()) return;
            const Word* d = data;
            const long long last = frames - 1;
            for (int ch = 0; ch < 2; ++ch)
            {
                const float v = grains.sample ([d, last, ch] (double p) -> float
                {
                    const auto i = (long long) p;
                    if (i < 0 || i > last) return 0.0f;
                    const float a = level (d[i * 2 + ch]);
                    const float b = i < last ? level (d[i * 2 + 2 + ch]) : a;
                    return a + (b - a) * (float) (p - (double) i);
                });
                (ch == 0 ? l : r) = v;
            }
            grains.advance (rate);
        }

    private:
        bc::AkaiGrains grains;
        const Word* data = nullptr;
        long long end = 0;
        double head = 0.0, sr = 0.0;
        int cycle = 0;
        bool feeding = false, begun = false;
    };
}
