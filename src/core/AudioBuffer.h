#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

// Planar 32-bit float audio. Every channel has the same number of frames.
class AudioBuffer
{
public:
    AudioBuffer() = default;
    AudioBuffer(int channels, int64_t frames, int sampleRate);

    int channels() const { return int(m_data.size()); }
    int64_t frames() const { return m_data.empty() ? 0 : int64_t(m_data[0].size()); }
    int sampleRate() const { return m_sampleRate; }
    void setSampleRate(int rate) { m_sampleRate = rate; }
    bool isEmpty() const { return frames() == 0; }
    double seconds() const { return m_sampleRate > 0 ? double(frames()) / m_sampleRate : 0.0; }

    float *channel(int c) { return m_data[std::size_t(c)].data(); }
    const float *channel(int c) const { return m_data[std::size_t(c)].data(); }
    std::vector<float> &channelVector(int c) { return m_data[std::size_t(c)]; }
    const std::vector<float> &channelVector(int c) const { return m_data[std::size_t(c)]; }

    void resize(int64_t frames);
    void setChannelCount(int channels); // new channels are silent

    // Copy of [start, start + count). Out-of-range parts are clipped.
    AudioBuffer slice(int64_t start, int64_t count) const;
    // Inserts `other` at `at`. Channel counts must match.
    void insert(int64_t at, const AudioBuffer &other);
    void remove(int64_t start, int64_t count);
    // Replaces [start, start + count) with `other` (which may have a different length).
    void replace(int64_t start, int64_t count, const AudioBuffer &other);

    // Interleaved conversions.
    static AudioBuffer fromInterleaved(const float *data, int64_t frames, int channels, int sampleRate);
    std::vector<float> interleaved(int64_t start = 0, int64_t count = -1) const;

    float peak() const;

private:
    std::vector<std::vector<float>> m_data;
    int m_sampleRate = 48000;
};
