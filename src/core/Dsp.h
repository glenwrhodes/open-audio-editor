#pragma once

#include "AudioBuffer.h"

#include <array>
#include <cmath>

// Native DSP. Every function works in place on the whole buffer it is given; the editor hands
// these a copy of the selection.
namespace Dsp {

inline double dbToGain(double db) { return std::pow(10.0, db / 20.0); }
double gainToDb(double gain); // -inf clamps to -200

void gain(AudioBuffer &b, double db);
// Scales so the peak reaches targetDb. perChannel scales each channel on its own.
void normalize(AudioBuffer &b, double targetDb, bool perChannel = false);

enum class FadeCurve { Linear, Logarithmic, Exponential, SCurve };
void fade(AudioBuffer &b, bool fadeIn, FadeCurve curve);

void reverse(AudioBuffer &b);
void invert(AudioBuffer &b);
void silence(AudioBuffer &b);
void removeDcOffset(AudioBuffer &b);
void swapChannels(AudioBuffer &b);
AudioBuffer toChannels(const AudioBuffer &b, int channels); // mixdown / duplicate

// ---------------------------------------------------------------- filters
struct Biquad
{
    double b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0;
    enum class Type { LowPass, HighPass, Peak, LowShelf, HighShelf, Notch, BandPass };
    static Biquad design(Type type, double sampleRate, double freq, double q, double gainDb = 0);
    // Direct form II transposed over one channel, starting from silent state.
    void process(float *x, int64_t n) const;
};
void applyBiquad(AudioBuffer &b, const Biquad &f);
// 12 dB/oct per stage (Butterworth Q for 1 and 2 stages, i.e. 12 or 24 dB/oct; 4 stages = 48).
void passFilter(AudioBuffer &b, bool highPass, double freq, int slopeDbPerOct);
void eqBand(AudioBuffer &b, Biquad::Type type, double freq, double q, double gainDb);
constexpr std::array<double, 10> kGraphicEqBands = {31.25, 62.5, 125, 250, 500, 1000, 2000, 4000, 8000, 16000};
void graphicEq(AudioBuffer &b, const std::array<double, 10> &gainsDb);
void humRemove(AudioBuffer &b, double baseHz, int harmonics, double q);

// ---------------------------------------------------------------- dynamics
struct CompressorSettings
{
    double thresholdDb = -20;
    double ratio = 4;
    double attackMs = 10;
    double releaseMs = 100;
    double kneeDb = 6;
    double makeupDb = 0;
};
void compress(AudioBuffer &b, const CompressorSettings &s);
// Static transfer curve: output level (dB) for a steady input level (dB), make-up gain included.
double compressorCurveDb(const CompressorSettings &s, double inputDb);
void limit(AudioBuffer &b, double ceilingDb, double releaseMs, double lookaheadMs = 5);
void gate(AudioBuffer &b, double thresholdDb, double attackMs, double holdMs, double releaseMs, double floorDb);

// Feedback delay: each repeat is `feedback` (0..0.95) times the last. Wet repeats are mixed in at
// wetGain; the dry signal is kept as is.
void echo(AudioBuffer &b, double delayMs, double feedback, double wetGain);

// ---------------------------------------------------------------- reverb
struct ReverbSettings
{
    double roomSize = 0.6; // 0..1
    double damping = 0.5;  // 0..1
    double width = 1.0;    // 0..1
    double wet = 0.3;      // 0..1
    double dry = 0.8;      // 0..1
    double preDelayMs = 10;
    double tailSeconds = 0; // extra silence appended so the tail isn't cut off
};
void reverb(AudioBuffer &b, const ReverbSettings &s);

// ---------------------------------------------------------------- generators
enum class Waveform { Sine, Square, Sawtooth, Triangle };
AudioBuffer tone(Waveform w, double freq, double amplitudeDb, double seconds, int sampleRate, int channels);
enum class NoiseColor { White, Pink, Brown };
AudioBuffer noise(NoiseColor c, double amplitudeDb, double seconds, int sampleRate, int channels,
                  unsigned seed = 12345);

// Nearest edge position to `frame` that sits on a zero crossing of the channel mix: the point between
// two samples where the waveform changes sign (or a sample that is exactly zero), placed on whichever
// side is closer to zero. Searches up to maxDistance frames either way; returns `frame` if none.
int64_t nearestZeroCrossing(const AudioBuffer &b, int64_t frame, int64_t maxDistance);

// Adds `src` (times gain) onto `dst` starting at `at`, growing `dst` when needed.
void mixInto(AudioBuffer &dst, int64_t at, const AudioBuffer &src, double gainDb = 0);

} // namespace Dsp
