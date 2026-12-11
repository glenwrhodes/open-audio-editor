#pragma once

#include "AudioBuffer.h"

#include <vector>

// Min/max pyramid used to draw waveforms quickly at any zoom level.
class PeakCache
{
public:
    void build(const AudioBuffer &b);
    void clear() { m_levels.clear(); }
    bool isEmpty() const { return m_levels.empty(); }

    // Min and max of channel `c` over [f0, f1). Reads raw samples for short spans.
    void range(const AudioBuffer &b, int c, int64_t f0, int64_t f1, float &mn, float &mx) const;

private:
    struct Level
    {
        int64_t block = 0;
        std::vector<std::vector<float>> mins, maxs; // [channel][block]
    };
    std::vector<Level> m_levels;
};
