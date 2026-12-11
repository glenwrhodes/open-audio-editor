#pragma once

#include "AudioBuffer.h"

#include <QString>
#include <vector>

namespace Analysis {

struct ChannelStats
{
    double peakDb = -200;
    double rmsDb = -200;
    double minSample = 0;
    double maxSample = 0;
    double dcOffsetPercent = 0;
    int64_t clipped = 0; // samples at or beyond full scale
};

struct Stats
{
    std::vector<ChannelStats> channels;
    double integratedLufs = -200; // ITU-R BS.1770-4, gated
    double loudnessRange = 0;     // LRA (EBU Tech 3342), in LU
    double maxMomentaryLufs = -200;
    double maxShortTermLufs = -200;
    double seconds = 0;
};
Stats stats(const AudioBuffer &b);

// Integrated loudness alone (cheaper than full stats when matching loudness).
double integratedLoudness(const AudioBuffer &b);

// ---------------------------------------------------------------- spectra
// In-place radix-2 FFT. size must be a power of two.
void fft(std::vector<double> &re, std::vector<double> &im);

// Average magnitude spectrum (Welch, Hann window, 50% overlap) of all channels mixed to mono.
// Returns fftSize/2 + 1 values in dBFS.
std::vector<double> averageSpectrum(const AudioBuffer &b, int fftSize);

// Magnitudes (dBFS, fftSize/2 + 1 values) of one Hann-windowed frame centred on `centre`.
void stftColumn(const float *x, int64_t frames, int64_t centre, int fftSize, std::vector<double> &outDb,
                std::vector<double> &scratchRe, std::vector<double> &scratchIm);

QString noteName(double freq);

} // namespace Analysis
