#include "AudioBuffer.h"

#include <algorithm>
#include <cmath>

AudioBuffer::AudioBuffer(int channels, int64_t frames, int sampleRate)
    : m_data(size_t(std::max(0, channels)), std::vector<float>(size_t(std::max<int64_t>(0, frames)), 0.0f)),
      m_sampleRate(sampleRate)
{
}

void AudioBuffer::resize(int64_t frames)
{
    for (auto &ch : m_data)
        ch.resize(size_t(std::max<int64_t>(0, frames)), 0.0f);
}

void AudioBuffer::setChannelCount(int channels)
{
    const int64_t n = frames();
    m_data.resize(size_t(std::max(0, channels)));
    for (auto &ch : m_data)
        ch.resize(size_t(n), 0.0f);
}

AudioBuffer AudioBuffer::slice(int64_t start, int64_t count) const
{
    const int64_t n = frames();
    start = std::clamp<int64_t>(start, 0, n);
    count = std::clamp<int64_t>(count, 0, n - start);
    AudioBuffer out;
    out.m_sampleRate = m_sampleRate;
    out.m_data.resize(m_data.size());
    for (size_t c = 0; c < m_data.size(); ++c)
        out.m_data[c].assign(m_data[c].begin() + start, m_data[c].begin() + start + count);
    return out;
}

void AudioBuffer::insert(int64_t at, const AudioBuffer &other)
{
    if (other.isEmpty())
        return;
    if (m_data.empty()) {
        *this = other;
        return;
    }
    at = std::clamp<int64_t>(at, 0, frames());
    for (size_t c = 0; c < m_data.size(); ++c) {
        const auto &src = other.m_data[std::min(c, other.m_data.size() - 1)];
        m_data[c].insert(m_data[c].begin() + at, src.begin(), src.end());
    }
}

void AudioBuffer::remove(int64_t start, int64_t count)
{
    const int64_t n = frames();
    start = std::clamp<int64_t>(start, 0, n);
    count = std::clamp<int64_t>(count, 0, n - start);
    if (count == 0)
        return;
    for (auto &ch : m_data)
        ch.erase(ch.begin() + start, ch.begin() + start + count);
}

void AudioBuffer::replace(int64_t start, int64_t count, const AudioBuffer &other)
{
    const int64_t n = frames();
    start = std::clamp<int64_t>(start, 0, n);
    count = std::clamp<int64_t>(count, 0, n - start);
    if (m_data.empty() || other.channels() != channels()) {
        // Channel layout changed: only a whole-buffer replace makes sense.
        if (start == 0 && count == n) {
            const int rate = m_sampleRate;
            *this = other;
            if (m_sampleRate <= 0)
                m_sampleRate = rate;
            return;
        }
    }
    const int64_t m = other.frames();
    for (size_t c = 0; c < m_data.size(); ++c) {
        auto &dst = m_data[c];
        const auto &src = other.m_data[std::min(c, other.m_data.size() - 1)];
        const int64_t common = std::min(count, m);
        std::copy(src.begin(), src.begin() + common, dst.begin() + start);
        if (m > count)
            dst.insert(dst.begin() + start + count, src.begin() + count, src.end());
        else if (m < count)
            dst.erase(dst.begin() + start + m, dst.begin() + start + count);
    }
}

AudioBuffer AudioBuffer::fromInterleaved(const float *data, int64_t frames, int channels, int sampleRate)
{
    AudioBuffer b(channels, frames, sampleRate);
    for (int c = 0; c < channels; ++c) {
        float *dst = b.channel(c);
        for (int64_t i = 0; i < frames; ++i)
            dst[i] = data[i * channels + c];
    }
    return b;
}

std::vector<float> AudioBuffer::interleaved(int64_t start, int64_t count) const
{
    const int64_t n = frames();
    start = std::clamp<int64_t>(start, 0, n);
    if (count < 0)
        count = n - start;
    count = std::clamp<int64_t>(count, 0, n - start);
    const int ch = channels();
    std::vector<float> out(static_cast<size_t>(count * ch));
    for (int c = 0; c < ch; ++c) {
        const float *src = channel(c) + start;
        for (int64_t i = 0; i < count; ++i)
            out[size_t(i * ch + c)] = src[i];
    }
    return out;
}

float AudioBuffer::peak() const
{
    float p = 0.0f;
    for (const auto &ch : m_data)
        for (float v : ch)
            p = std::max(p, std::fabs(v));
    return p;
}
