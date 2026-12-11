#include "Dsp.h"

#include <algorithm>
#include <deque>
#include <random>

namespace {
constexpr double kPi = 3.14159265358979323846;

double coefMs(double ms, int rate)
{
    if (ms <= 0)
        return 0.0;
    return std::exp(-1.0 / (ms * 0.001 * rate));
}
} // namespace

namespace Dsp {

double gainToDb(double g)
{
    return g <= 1e-10 ? -200.0 : 20.0 * std::log10(g);
}

void gain(AudioBuffer &b, double db)
{
    const float g = float(dbToGain(db));
    for (int c = 0; c < b.channels(); ++c) {
        float *x = b.channel(c);
        for (int64_t i = 0, n = b.frames(); i < n; ++i)
            x[i] *= g;
    }
}

void normalize(AudioBuffer &b, double targetDb, bool perChannel)
{
    const double target = dbToGain(targetDb);
    if (perChannel) {
        for (int c = 0; c < b.channels(); ++c) {
            float *x = b.channel(c);
            float p = 0;
            for (int64_t i = 0, n = b.frames(); i < n; ++i)
                p = std::max(p, std::fabs(x[i]));
            if (p <= 1e-9f)
                continue;
            const float g = float(target / p);
            for (int64_t i = 0, n = b.frames(); i < n; ++i)
                x[i] *= g;
        }
        return;
    }
    const float p = b.peak();
    if (p <= 1e-9f)
        return;
    gain(b, gainToDb(target / p));
}

void fade(AudioBuffer &b, bool fadeIn, FadeCurve curve)
{
    const int64_t n = b.frames();
    if (n < 2)
        return;
    for (int64_t i = 0; i < n; ++i) {
        double t = double(i) / double(n - 1); // 0..1 along the fade-in
        if (!fadeIn)
            t = 1.0 - t;
        double g = t;
        switch (curve) {
        case FadeCurve::Linear:
            break;
        case FadeCurve::Logarithmic: // fast start, slow finish
            g = std::log10(1.0 + 9.0 * t);
            break;
        case FadeCurve::Exponential: // slow start, fast finish
            g = t * t * t;
            break;
        case FadeCurve::SCurve:
            g = 0.5 - 0.5 * std::cos(kPi * t);
            break;
        }
        for (int c = 0; c < b.channels(); ++c)
            b.channel(c)[i] *= float(g);
    }
}

void reverse(AudioBuffer &b)
{
    for (int c = 0; c < b.channels(); ++c)
        std::reverse(b.channelVector(c).begin(), b.channelVector(c).end());
}

void invert(AudioBuffer &b)
{
    for (int c = 0; c < b.channels(); ++c)
        for (float &v : b.channelVector(c))
            v = -v;
}

void silence(AudioBuffer &b)
{
    for (int c = 0; c < b.channels(); ++c)
        std::fill(b.channelVector(c).begin(), b.channelVector(c).end(), 0.0f);
}

void removeDcOffset(AudioBuffer &b)
{
    for (int c = 0; c < b.channels(); ++c) {
        auto &v = b.channelVector(c);
        if (v.empty())
            continue;
        double sum = 0;
        for (float s : v)
            sum += s;
        const float mean = float(sum / double(v.size()));
        for (float &s : v)
            s -= mean;
    }
}

void swapChannels(AudioBuffer &b)
{
    if (b.channels() >= 2)
        std::swap(b.channelVector(0), b.channelVector(1));
}

AudioBuffer toChannels(const AudioBuffer &b, int channels)
{
    const int in = b.channels();
    if (channels == in || in == 0)
        return b;
    AudioBuffer out(channels, b.frames(), b.sampleRate());
    if (channels == 1) {
        const float k = 1.0f / float(in);
        float *dst = out.channel(0);
        for (int c = 0; c < in; ++c) {
            const float *src = b.channel(c);
            for (int64_t i = 0, n = b.frames(); i < n; ++i)
                dst[i] += src[i] * k;
        }
    } else {
        for (int c = 0; c < channels; ++c)
            out.channelVector(c) = b.channelVector(std::min(c, in - 1));
    }
    return out;
}

// ---------------------------------------------------------------- filters

Biquad Biquad::design(Type type, double rate, double freq, double q, double gainDb)
{
    freq = std::clamp(freq, 1.0, rate * 0.499);
    q = std::max(q, 0.05);
    const double A = std::pow(10.0, gainDb / 40.0);
    const double w0 = 2.0 * kPi * freq / rate;
    const double cw = std::cos(w0), sw = std::sin(w0);
    const double alpha = sw / (2.0 * q);
    double b0 = 1, b1 = 0, b2 = 0, a0 = 1, a1 = 0, a2 = 0;
    switch (type) {
    case Type::LowPass:
        b0 = (1 - cw) / 2; b1 = 1 - cw; b2 = (1 - cw) / 2;
        a0 = 1 + alpha; a1 = -2 * cw; a2 = 1 - alpha;
        break;
    case Type::HighPass:
        b0 = (1 + cw) / 2; b1 = -(1 + cw); b2 = (1 + cw) / 2;
        a0 = 1 + alpha; a1 = -2 * cw; a2 = 1 - alpha;
        break;
    case Type::BandPass:
        b0 = alpha; b1 = 0; b2 = -alpha;
        a0 = 1 + alpha; a1 = -2 * cw; a2 = 1 - alpha;
        break;
    case Type::Notch:
        b0 = 1; b1 = -2 * cw; b2 = 1;
        a0 = 1 + alpha; a1 = -2 * cw; a2 = 1 - alpha;
        break;
    case Type::Peak:
        b0 = 1 + alpha * A; b1 = -2 * cw; b2 = 1 - alpha * A;
        a0 = 1 + alpha / A; a1 = -2 * cw; a2 = 1 - alpha / A;
        break;
    case Type::LowShelf: {
        const double sq = 2 * std::sqrt(A) * alpha;
        b0 = A * ((A + 1) - (A - 1) * cw + sq);
        b1 = 2 * A * ((A - 1) - (A + 1) * cw);
        b2 = A * ((A + 1) - (A - 1) * cw - sq);
        a0 = (A + 1) + (A - 1) * cw + sq;
        a1 = -2 * ((A - 1) + (A + 1) * cw);
        a2 = (A + 1) + (A - 1) * cw - sq;
        break;
    }
    case Type::HighShelf: {
        const double sq = 2 * std::sqrt(A) * alpha;
        b0 = A * ((A + 1) + (A - 1) * cw + sq);
        b1 = -2 * A * ((A - 1) + (A + 1) * cw);
        b2 = A * ((A + 1) + (A - 1) * cw - sq);
        a0 = (A + 1) - (A - 1) * cw + sq;
        a1 = 2 * ((A - 1) - (A + 1) * cw);
        a2 = (A + 1) - (A - 1) * cw - sq;
        break;
    }
    }
    Biquad f;
    f.b0 = b0 / a0; f.b1 = b1 / a0; f.b2 = b2 / a0; f.a1 = a1 / a0; f.a2 = a2 / a0;
    return f;
}

void Biquad::process(float *x, int64_t n) const
{
    double z1 = 0, z2 = 0;
    for (int64_t i = 0; i < n; ++i) {
        const double in = x[i];
        const double out = b0 * in + z1;
        z1 = b1 * in - a1 * out + z2;
        z2 = b2 * in - a2 * out;
        x[i] = float(out);
    }
}

void applyBiquad(AudioBuffer &b, const Biquad &f)
{
    for (int c = 0; c < b.channels(); ++c)
        f.process(b.channel(c), b.frames());
}

void passFilter(AudioBuffer &b, bool highPass, double freq, int slope)
{
    const auto type = highPass ? Biquad::Type::HighPass : Biquad::Type::LowPass;
    // Butterworth cascades: Q values for 2nd, 4th and 8th order.
    std::vector<double> qs;
    if (slope <= 12)
        qs = {0.70710678};
    else if (slope <= 24)
        qs = {0.54119610, 1.30656296};
    else
        qs = {0.50979558, 0.60134489, 0.89997622, 2.56291545};
    for (double q : qs)
        applyBiquad(b, Biquad::design(type, b.sampleRate(), freq, q));
}

void eqBand(AudioBuffer &b, Biquad::Type type, double freq, double q, double gainDb)
{
    applyBiquad(b, Biquad::design(type, b.sampleRate(), freq, q, gainDb));
}

void graphicEq(AudioBuffer &b, const std::array<double, 10> &gains)
{
    for (size_t i = 0; i < kGraphicEqBands.size(); ++i) {
        if (std::fabs(gains[i]) < 0.01)
            continue;
        if (kGraphicEqBands[i] >= b.sampleRate() * 0.45)
            continue;
        applyBiquad(b, Biquad::design(Biquad::Type::Peak, b.sampleRate(), kGraphicEqBands[i], 1.4, gains[i]));
    }
}

void humRemove(AudioBuffer &b, double baseHz, int harmonics, double q)
{
    for (int h = 1; h <= harmonics; ++h) {
        const double f = baseHz * h;
        if (f >= b.sampleRate() * 0.45)
            break;
        applyBiquad(b, Biquad::design(Biquad::Type::Notch, b.sampleRate(), f, q * h));
    }
}

// ---------------------------------------------------------------- dynamics

void compress(AudioBuffer &b, const CompressorSettings &s)
{
    const int rate = b.sampleRate();
    const double att = coefMs(s.attackMs, rate), rel = coefMs(s.releaseMs, rate);
    double grDb = 0; // smoothed gain reduction (<= 0)
    for (int64_t i = 0, n = b.frames(); i < n; ++i) {
        float p = 0;
        for (int c = 0; c < b.channels(); ++c)
            p = std::max(p, std::fabs(b.channel(c)[i]));
        const double x = gainToDb(p);
        const double target = compressorCurveDb(s, x) - s.makeupDb - x; // <= 0
        const double k = target < grDb ? att : rel;
        grDb = target + k * (grDb - target);
        const float g = float(dbToGain(grDb + s.makeupDb));
        for (int c = 0; c < b.channels(); ++c)
            b.channel(c)[i] *= g;
    }
}

double compressorCurveDb(const CompressorSettings &s, double x)
{
    const double T = s.thresholdDb, R = std::max(1.0, s.ratio), W = std::max(0.0, s.kneeDb);
    double y;
    if (2 * (x - T) < -W)
        y = x;
    else if (W > 0 && 2 * std::fabs(x - T) <= W)
        y = x + (1 / R - 1) * (x - T + W / 2) * (x - T + W / 2) / (2 * W);
    else
        y = T + (x - T) / R;
    return y + s.makeupDb;
}

void limit(AudioBuffer &b, double ceilingDb, double releaseMs, double lookaheadMs)
{
    const int64_t n = b.frames();
    if (n == 0)
        return;
    const double ceiling = dbToGain(ceilingDb);
    const int64_t L = std::max<int64_t>(1, int64_t(lookaheadMs * 0.001 * b.sampleRate()));
    // Gain needed at each sample (linked across channels).
    std::vector<float> need(static_cast<size_t>(n));
    for (int64_t i = 0; i < n; ++i) {
        float p = 0;
        for (int c = 0; c < b.channels(); ++c)
            p = std::max(p, std::fabs(b.channel(c)[i]));
        need[size_t(i)] = p > ceiling ? float(ceiling / p) : 1.0f;
    }
    // Minimum over the look-ahead window [i, i + L] (monotonic deque).
    std::vector<float> target(static_cast<size_t>(n));
    std::deque<int64_t> dq;
    int64_t next = 0;
    for (int64_t i = 0; i < n; ++i) {
        while (next < n && next <= i + L) {
            while (!dq.empty() && need[size_t(dq.back())] >= need[size_t(next)])
                dq.pop_back();
            dq.push_back(next++);
        }
        while (dq.front() < i)
            dq.pop_front();
        target[size_t(i)] = need[size_t(dq.front())];
    }
    const double rel = coefMs(releaseMs, b.sampleRate());
    const double att = coefMs(lookaheadMs / 3.0, b.sampleRate());
    double env = 1.0;
    for (int64_t i = 0; i < n; ++i) {
        const double t = target[size_t(i)];
        env = t < env ? t + att * (env - t) : t + rel * (env - t);
        const double g = std::min(env, double(need[size_t(i)])); // never let a peak through
        for (int c = 0; c < b.channels(); ++c)
            b.channel(c)[i] *= float(g);
    }
}

void gate(AudioBuffer &b, double thresholdDb, double attackMs, double holdMs, double releaseMs, double floorDb)
{
    const int rate = b.sampleRate();
    const double thr = dbToGain(thresholdDb), floor = dbToGain(floorDb);
    const double envRel = coefMs(20, rate);
    const double att = coefMs(attackMs, rate), rel = coefMs(releaseMs, rate);
    const int64_t hold = int64_t(holdMs * 0.001 * rate);
    double env = 0, g = floor;
    int64_t holdLeft = 0;
    for (int64_t i = 0, n = b.frames(); i < n; ++i) {
        float p = 0;
        for (int c = 0; c < b.channels(); ++c)
            p = std::max(p, std::fabs(b.channel(c)[i]));
        env = p > env ? p : p + envRel * (env - p);
        double target;
        if (env >= thr) {
            target = 1.0;
            holdLeft = hold;
        } else if (holdLeft > 0) {
            target = 1.0;
            --holdLeft;
        } else {
            target = floor;
        }
        g = target > g ? target + att * (g - target) : target + rel * (g - target);
        for (int c = 0; c < b.channels(); ++c)
            b.channel(c)[i] *= float(g);
    }
}

void echo(AudioBuffer &b, double delayMs, double feedback, double wetGain)
{
    const int64_t d = std::max<int64_t>(1, int64_t(delayMs * 0.001 * b.sampleRate()));
    const float fb = float(std::clamp(feedback, 0.0, 0.95));
    const float wet = float(wetGain);
    for (int c = 0; c < b.channels(); ++c) {
        float *x = b.channel(c);
        std::vector<float> line(static_cast<size_t>(d), 0.0f); // circular delay line
        size_t idx = 0;
        for (int64_t i = 0, n = b.frames(); i < n; ++i) {
            const float delayed = line[idx];
            line[idx] = x[i] + delayed * fb;
            idx = (idx + 1) % line.size();
            x[i] += delayed * wet;
        }
    }
}

// ---------------------------------------------------------------- reverb (Freeverb topology)

namespace {
struct Comb
{
    std::vector<float> buf;
    size_t idx = 0;
    float store = 0;
    float process(float in, float feedback, float damp)
    {
        const float out = buf[idx];
        store = out * (1 - damp) + store * damp;
        buf[idx] = in + store * feedback;
        if (++idx >= buf.size())
            idx = 0;
        return out;
    }
};
struct AllPass
{
    std::vector<float> buf;
    size_t idx = 0;
    float process(float in)
    {
        const float b = buf[idx];
        const float out = -in + b;
        buf[idx] = in + b * 0.5f;
        if (++idx >= buf.size())
            idx = 0;
        return out;
    }
};
struct FreeverbChannel
{
    std::array<Comb, 8> combs;
    std::array<AllPass, 4> allpasses;
    FreeverbChannel(double scale, int spread)
    {
        static const int combT[8] = {1116, 1188, 1277, 1356, 1422, 1491, 1557, 1617};
        static const int apT[4] = {556, 441, 341, 225};
        for (int i = 0; i < 8; ++i)
            combs[size_t(i)].buf.assign(size_t(std::max(1.0, (combT[i] + spread) * scale)), 0.0f);
        for (int i = 0; i < 4; ++i)
            allpasses[size_t(i)].buf.assign(size_t(std::max(1.0, (apT[i] + spread) * scale)), 0.0f);
    }
    float process(float in, float fb, float damp)
    {
        float acc = 0;
        for (auto &c : combs)
            acc += c.process(in, fb, damp);
        for (auto &a : allpasses)
            acc = a.process(acc);
        return acc;
    }
};
} // namespace

void reverb(AudioBuffer &b, const ReverbSettings &s)
{
    const int rate = b.sampleRate();
    if (s.tailSeconds > 0)
        b.resize(b.frames() + int64_t(s.tailSeconds * rate));
    const double scale = rate / 44100.0;
    FreeverbChannel left(scale, 0), right(scale, 23);
    const float fb = float(std::clamp(s.roomSize, 0.0, 1.0) * 0.28 + 0.7);
    const float damp = float(std::clamp(s.damping, 0.0, 1.0) * 0.4);
    const float wet = float(s.wet * 3.0);
    const float wet1 = wet * float(s.width / 2 + 0.5), wet2 = wet * float((1 - s.width) / 2);
    const float dry = float(s.dry);
    const int64_t pre = int64_t(s.preDelayMs * 0.001 * rate);
    std::vector<float> preBuf(size_t(std::max<int64_t>(1, pre)), 0.0f);
    size_t preIdx = 0;
    const int ch = b.channels();
    for (int64_t i = 0, n = b.frames(); i < n; ++i) {
        float in = 0;
        for (int c = 0; c < ch; ++c)
            in += b.channel(c)[i];
        in *= 0.015f * (ch > 1 ? 1.0f : 2.0f);
        if (pre > 0) {
            const float d = preBuf[preIdx];
            preBuf[preIdx] = in;
            preIdx = (preIdx + 1) % preBuf.size();
            in = d;
        }
        const float l = left.process(in, fb, damp);
        if (ch == 1) {
            b.channel(0)[i] = b.channel(0)[i] * dry + l * wet;
            continue;
        }
        const float r = right.process(in, fb, damp);
        float *L = b.channel(0), *R = b.channel(1);
        const float dl = L[i], dr = R[i];
        L[i] = l * wet1 + r * wet2 + dl * dry;
        R[i] = r * wet1 + l * wet2 + dr * dry;
        for (int c = 2; c < ch; ++c)
            b.channel(c)[i] = b.channel(c)[i] * dry + (l + r) * 0.5f * wet;
    }
}

// ---------------------------------------------------------------- generators

AudioBuffer tone(Waveform w, double freq, double amplitudeDb, double seconds, int rate, int channels)
{
    const int64_t n = int64_t(std::max(0.0, seconds) * rate);
    AudioBuffer b(std::max(1, channels), n, rate);
    const double amp = dbToGain(amplitudeDb);
    double phase = 0;
    const double inc = freq / rate;
    float *x = b.channel(0);
    for (int64_t i = 0; i < n; ++i) {
        double v = 0;
        switch (w) {
        case Waveform::Sine:
            v = std::sin(2 * kPi * phase);
            break;
        case Waveform::Square:
            v = phase < 0.5 ? 1.0 : -1.0;
            break;
        case Waveform::Sawtooth:
            v = 2.0 * phase - 1.0;
            break;
        case Waveform::Triangle:
            v = phase < 0.5 ? 4.0 * phase - 1.0 : 3.0 - 4.0 * phase;
            break;
        }
        x[i] = float(v * amp);
        phase += inc;
        phase -= std::floor(phase);
    }
    for (int c = 1; c < b.channels(); ++c)
        b.channelVector(c) = b.channelVector(0);
    return b;
}

AudioBuffer noise(NoiseColor color, double amplitudeDb, double seconds, int rate, int channels, unsigned seed)
{
    const int64_t n = int64_t(std::max(0.0, seconds) * rate);
    AudioBuffer b(std::max(1, channels), n, rate);
    std::mt19937 rng(seed);
    std::uniform_real_distribution<float> uni(-1.0f, 1.0f);
    for (int c = 0; c < b.channels(); ++c) {
        float *x = b.channel(c);
        double b0 = 0, b1 = 0, b2 = 0, b3 = 0, b4 = 0, b5 = 0, b6 = 0, brown = 0;
        for (int64_t i = 0; i < n; ++i) {
            const double white = uni(rng);
            double v = white;
            if (color == NoiseColor::Pink) { // Paul Kellet's refined filter
                b0 = 0.99886 * b0 + white * 0.0555179;
                b1 = 0.99332 * b1 + white * 0.0750759;
                b2 = 0.96900 * b2 + white * 0.1538520;
                b3 = 0.86650 * b3 + white * 0.3104856;
                b4 = 0.55000 * b4 + white * 0.5329522;
                b5 = -0.7616 * b5 - white * 0.0168980;
                v = (b0 + b1 + b2 + b3 + b4 + b5 + b6 + white * 0.5362) * 0.11;
                b6 = white * 0.115926;
            } else if (color == NoiseColor::Brown) {
                brown = (brown + 0.02 * white) / 1.02;
                v = brown * 3.5;
            }
            x[i] = float(v);
        }
    }
    normalize(b, amplitudeDb);
    return b;
}

int64_t nearestZeroCrossing(const AudioBuffer &b, int64_t frame, int64_t maxDistance)
{
    const int64_t n = b.frames();
    const int ch = b.channels();
    if (n < 2 || ch == 0)
        return frame;
    frame = std::clamp<int64_t>(frame, 0, n);
    auto mix = [&](int64_t i) {
        float v = 0;
        for (int c = 0; c < ch; ++c)
            v += b.channel(c)[i];
        return v / float(ch);
    };
    // Edge e sits between samples e-1 and e. It's a crossing when they differ in sign or one is zero.
    auto crossingAt = [&](int64_t e, int64_t &best) {
        if (e <= 0 || e >= n)
            return false;
        const float a = mix(e - 1), c = mix(e);
        if (!(a == 0.0f || c == 0.0f || (a < 0) != (c < 0)))
            return false;
        best = std::fabs(c) <= std::fabs(a) ? e : e - 1;
        return true;
    };
    for (int64_t d = 0; d <= maxDistance; ++d) {
        int64_t best;
        if (crossingAt(frame - d, best) || crossingAt(frame + d, best))
            return best;
        if (frame - d <= 0 && frame + d >= n)
            break;
    }
    return frame;
}

void mixInto(AudioBuffer &dst, int64_t at, const AudioBuffer &src, double gainDb)
{
    if (src.isEmpty())
        return;
    if (dst.channels() == 0)
        dst = AudioBuffer(src.channels(), 0, src.sampleRate());
    at = std::max<int64_t>(0, at);
    if (at + src.frames() > dst.frames())
        dst.resize(at + src.frames());
    const float g = float(dbToGain(gainDb));
    for (int c = 0; c < dst.channels(); ++c) {
        float *d = dst.channel(c) + at;
        const float *s = src.channel(std::min(c, src.channels() - 1));
        for (int64_t i = 0, n = src.frames(); i < n; ++i)
            d[i] += s[i] * g;
    }
}

} // namespace Dsp
