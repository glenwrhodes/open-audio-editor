#include "Analysis.h"

#include <algorithm>
#include <cmath>

namespace {
constexpr double kPi = 3.14159265358979323846;

struct Bq
{
    double b0, b1, b2, a1, a2;
};

// K-weighting filters from ITU-R BS.1770, re-derived for any sample rate (as libebur128 does).
void kWeighting(int rate, Bq &shelf, Bq &hp)
{
    {
        const double f0 = 1681.974450955533, G = 3.999843853973347, Q = 0.7071752369554196;
        const double K = std::tan(kPi * f0 / rate);
        const double Vh = std::pow(10.0, G / 20.0);
        const double Vb = std::pow(Vh, 0.4996667741545416);
        const double a0 = 1.0 + K / Q + K * K;
        shelf = {(Vh + Vb * K / Q + K * K) / a0, 2.0 * (K * K - Vh) / a0, (Vh - Vb * K / Q + K * K) / a0,
                 2.0 * (K * K - 1.0) / a0, (1.0 - K / Q + K * K) / a0};
    }
    {
        const double f0 = 38.13547087602444, Q = 0.5003270373238773;
        const double K = std::tan(kPi * f0 / rate);
        const double a0 = 1.0 + K / Q + K * K;
        hp = {1.0, -2.0, 1.0, 2.0 * (K * K - 1.0) / a0, (1.0 - K / Q + K * K) / a0};
    }
}

// Weighted mean-square power of each 100 ms segment, summed over channels.
std::vector<double> segmentPowers(const AudioBuffer &b, int64_t &segLen)
{
    const int rate = b.sampleRate();
    segLen = std::max<int64_t>(1, rate / 10);
    const int64_t n = b.frames();
    const int64_t segs = n / segLen;
    std::vector<double> power(size_t(segs), 0.0);
    Bq shelf, hp;
    kWeighting(rate, shelf, hp);
    const int ch = b.channels();
    for (int c = 0; c < ch; ++c) {
        double w = 1.0;
        if (ch == 6) {
            if (c == 3)
                continue; // LFE
            if (c >= 4)
                w = 1.41;
        }
        const float *x = b.channel(c);
        double s1 = 0, s2 = 0, h1 = 0, h2 = 0; // DF2T states
        for (int64_t s = 0; s < segs; ++s) {
            double acc = 0;
            for (int64_t i = s * segLen, e = i + segLen; i < e; ++i) {
                const double in = x[i];
                const double y1 = shelf.b0 * in + s1;
                s1 = shelf.b1 * in - shelf.a1 * y1 + s2;
                s2 = shelf.b2 * in - shelf.a2 * y1;
                const double y2 = hp.b0 * y1 + h1;
                h1 = hp.b1 * y1 - hp.a1 * y2 + h2;
                h2 = hp.b2 * y1 - hp.a2 * y2;
                acc += y2 * y2;
            }
            power[size_t(s)] += w * acc / double(segLen);
        }
    }
    return power;
}

double lufs(double power) { return power <= 1e-20 ? -200.0 : -0.691 + 10.0 * std::log10(power); }

// Loudness of windows `width` segments long, sliding one segment at a time.
std::vector<double> windowPowers(const std::vector<double> &seg, size_t width)
{
    std::vector<double> out;
    if (seg.size() < width)
        return out;
    double sum = 0;
    for (size_t i = 0; i < width; ++i)
        sum += seg[i];
    out.push_back(sum / double(width));
    for (size_t i = width; i < seg.size(); ++i) {
        sum += seg[i] - seg[i - width];
        out.push_back(std::max(0.0, sum) / double(width));
    }
    return out;
}

double gatedIntegrated(const std::vector<double> &blocks)
{
    double sum = 0;
    int count = 0;
    for (double p : blocks)
        if (lufs(p) > -70.0) {
            sum += p;
            ++count;
        }
    if (count == 0)
        return -200.0;
    const double relGate = lufs(sum / count) - 10.0;
    sum = 0;
    count = 0;
    for (double p : blocks)
        if (lufs(p) > -70.0 && lufs(p) > relGate) {
            sum += p;
            ++count;
        }
    return count ? lufs(sum / count) : -200.0;
}

} // namespace

namespace Analysis {

double integratedLoudness(const AudioBuffer &b)
{
    int64_t segLen = 0;
    const auto seg = segmentPowers(b, segLen);
    return gatedIntegrated(windowPowers(seg, 4));
}

Stats stats(const AudioBuffer &b)
{
    Stats st;
    st.seconds = b.seconds();
    const int64_t n = b.frames();
    for (int c = 0; c < b.channels(); ++c) {
        ChannelStats cs;
        const float *x = b.channel(c);
        double sumSq = 0, sum = 0, mn = 0, mx = 0;
        for (int64_t i = 0; i < n; ++i) {
            const double v = x[i];
            sumSq += v * v;
            sum += v;
            mn = std::min(mn, v);
            mx = std::max(mx, v);
            if (std::fabs(v) >= 0.99997)
                ++cs.clipped;
        }
        cs.minSample = mn;
        cs.maxSample = mx;
        const double peak = std::max(std::fabs(mn), std::fabs(mx));
        cs.peakDb = peak > 0 ? 20 * std::log10(peak) : -200;
        cs.rmsDb = n > 0 && sumSq > 0 ? 10 * std::log10(sumSq / double(n)) : -200;
        cs.dcOffsetPercent = n > 0 ? 100.0 * sum / double(n) : 0;
        st.channels.push_back(cs);
    }
    int64_t segLen = 0;
    const auto seg = segmentPowers(b, segLen);
    const auto momentary = windowPowers(seg, 4);
    st.integratedLufs = gatedIntegrated(momentary);
    for (double p : momentary)
        st.maxMomentaryLufs = std::max(st.maxMomentaryLufs, lufs(p));
    const auto shortTerm = windowPowers(seg, 30);
    std::vector<double> stLufs;
    double absSum = 0;
    int absCount = 0;
    for (double p : shortTerm) {
        const double l = lufs(p);
        st.maxShortTermLufs = std::max(st.maxShortTermLufs, l);
        if (l > -70.0) {
            absSum += p;
            ++absCount;
        }
    }
    if (absCount > 0) {
        const double relGate = lufs(absSum / absCount) - 20.0;
        for (double p : shortTerm)
            if (lufs(p) > -70.0 && lufs(p) > relGate)
                stLufs.push_back(lufs(p));
        if (stLufs.size() >= 2) {
            std::sort(stLufs.begin(), stLufs.end());
            auto pct = [&](double q) {
                const double idx = q * double(stLufs.size() - 1);
                const size_t lo = size_t(std::floor(idx));
                const size_t hi = std::min(stLufs.size() - 1, lo + 1);
                return stLufs[lo] + (stLufs[hi] - stLufs[lo]) * (idx - double(lo));
            };
            st.loudnessRange = pct(0.95) - pct(0.10);
        }
    }
    return st;
}

void fft(std::vector<double> &re, std::vector<double> &im)
{
    const size_t n = re.size();
    for (size_t i = 1, j = 0; i < n; ++i) {
        size_t bit = n >> 1;
        for (; j & bit; bit >>= 1)
            j ^= bit;
        j ^= bit;
        if (i < j) {
            std::swap(re[i], re[j]);
            std::swap(im[i], im[j]);
        }
    }
    for (size_t len = 2; len <= n; len <<= 1) {
        const double ang = -2 * kPi / double(len);
        const double wr = std::cos(ang), wi = std::sin(ang);
        for (size_t i = 0; i < n; i += len) {
            double cr = 1, ci = 0;
            for (size_t k = 0; k < len / 2; ++k) {
                const size_t a = i + k, b = i + k + len / 2;
                const double tr = re[b] * cr - im[b] * ci;
                const double ti = re[b] * ci + im[b] * cr;
                re[b] = re[a] - tr;
                im[b] = im[a] - ti;
                re[a] += tr;
                im[a] += ti;
                const double nr = cr * wr - ci * wi;
                ci = cr * wi + ci * wr;
                cr = nr;
            }
        }
    }
}

std::vector<double> averageSpectrum(const AudioBuffer &b, int fftSize)
{
    const int half = fftSize / 2 + 1;
    std::vector<double> acc(size_t(half), 0.0);
    const int64_t n = b.frames();
    if (n == 0 || b.channels() == 0)
        return std::vector<double>(size_t(half), -200.0);
    std::vector<double> window(static_cast<size_t>(fftSize));
    double wsum = 0;
    for (int i = 0; i < fftSize; ++i) {
        window[size_t(i)] = 0.5 - 0.5 * std::cos(2 * kPi * i / (fftSize - 1));
        wsum += window[size_t(i)];
    }
    std::vector<double> re(static_cast<size_t>(fftSize)), im(static_cast<size_t>(fftSize));
    int frames = 0;
    const int64_t hop = fftSize / 2;
    // Cap the work for very long selections: at most ~4000 frames, evenly spread.
    const int64_t total = std::max<int64_t>(1, (n - fftSize) / hop + 1);
    const int64_t stride = std::max<int64_t>(1, total / 4000);
    for (int64_t f = 0; f < total; f += stride) {
        const int64_t start = f * hop;
        for (int i = 0; i < fftSize; ++i) {
            double v = 0;
            const int64_t idx = start + i;
            if (idx < n)
                for (int c = 0; c < b.channels(); ++c)
                    v += b.channel(c)[idx];
            re[size_t(i)] = v / b.channels() * window[size_t(i)];
            im[size_t(i)] = 0;
        }
        fft(re, im);
        for (int k = 0; k < half; ++k)
            acc[size_t(k)] += re[size_t(k)] * re[size_t(k)] + im[size_t(k)] * im[size_t(k)];
        ++frames;
    }
    std::vector<double> out(static_cast<size_t>(half));
    const double norm = 2.0 / wsum;
    for (int k = 0; k < half; ++k) {
        const double mag = std::sqrt(acc[size_t(k)] / std::max(1, frames)) * norm;
        out[size_t(k)] = mag > 1e-10 ? 20 * std::log10(mag) : -200.0;
    }
    return out;
}

void stftColumn(const float *x, int64_t frames, int64_t centre, int fftSize, std::vector<double> &outDb,
                std::vector<double> &re, std::vector<double> &im)
{
    re.assign(size_t(fftSize), 0.0);
    im.assign(size_t(fftSize), 0.0);
    const int64_t start = centre - fftSize / 2;
    double wsum = 0;
    for (int i = 0; i < fftSize; ++i) {
        const double w = 0.5 - 0.5 * std::cos(2 * kPi * i / (fftSize - 1));
        wsum += w;
        const int64_t idx = start + i;
        if (idx >= 0 && idx < frames)
            re[size_t(i)] = x[idx] * w;
    }
    fft(re, im);
    const int half = fftSize / 2 + 1;
    outDb.resize(size_t(half));
    const double norm = 2.0 / wsum;
    for (int k = 0; k < half; ++k) {
        const double mag = std::sqrt(re[size_t(k)] * re[size_t(k)] + im[size_t(k)] * im[size_t(k)]) * norm;
        outDb[size_t(k)] = mag > 1e-10 ? 20 * std::log10(mag) : -200.0;
    }
}

QString noteName(double freq)
{
    if (freq <= 0)
        return {};
    static const char *names[12] = {"C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"};
    const double midi = 69 + 12 * std::log2(freq / 440.0);
    const int m = int(std::lround(midi));
    const int cents = int(std::lround((midi - m) * 100));
    QString s = QString::fromLatin1(names[((m % 12) + 12) % 12]) + QString::number(m / 12 - 1);
    if (cents != 0)
        s += QStringLiteral(" %1%2¢").arg(cents > 0 ? QStringLiteral("+") : QString()).arg(cents);
    return s;
}

} // namespace Analysis
