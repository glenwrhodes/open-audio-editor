#include "AudioEngine.h"

#include <QAudioDevice>
#include <QAudioSink>
#include <QAudioSource>
#include <QIODevice>
#include <QMediaDevices>
#include <QTimer>
#include <algorithm>
#include <cmath>
#include <cstring>

namespace {

void writeSample(char *dst, QAudioFormat::SampleFormat f, float v)
{
    v = std::clamp(v, -1.0f, 1.0f);
    switch (f) {
    case QAudioFormat::Float:
        std::memcpy(dst, &v, 4);
        break;
    case QAudioFormat::Int16: {
        const qint16 s = qint16(std::lround(v * 32767.0f));
        std::memcpy(dst, &s, 2);
        break;
    }
    case QAudioFormat::Int32: {
        const qint32 s = qint32(std::llround(double(v) * 2147483647.0));
        std::memcpy(dst, &s, 4);
        break;
    }
    case QAudioFormat::UInt8: {
        const quint8 s = quint8(std::lround(v * 127.0f + 128.0f));
        *dst = char(s);
        break;
    }
    default:
        break;
    }
}

float readSample(const char *src, QAudioFormat::SampleFormat f)
{
    switch (f) {
    case QAudioFormat::Float: {
        float v;
        std::memcpy(&v, src, 4);
        return v;
    }
    case QAudioFormat::Int16: {
        qint16 v;
        std::memcpy(&v, src, 2);
        return v / 32768.0f;
    }
    case QAudioFormat::Int32: {
        qint32 v;
        std::memcpy(&v, src, 4);
        return float(v / 2147483648.0);
    }
    case QAudioFormat::UInt8:
        return (quint8(*src) - 128) / 128.0f;
    default:
        return 0;
    }
}

} // namespace

// Pull-mode source for QAudioSink: resamples (linear) and maps channels to the device on the fly.
class PlaybackDevice : public QIODevice
{
public:
    PlaybackDevice(const AudioBuffer *src, const QAudioFormat &fmt, int64_t from, int64_t stopAt, bool loop,
                   int64_t loopStart, int64_t loopEnd)
        : m_src(src), m_fmt(fmt), m_loop(loop), m_loopStart(loopStart), m_loopEnd(loopEnd)
    {
        m_ratio = double(src->sampleRate()) / fmt.sampleRate();
        m_pos = double(from);
        m_end = stopAt > from ? double(stopAt) : double(src->frames());
        if (m_loop && m_loopEnd <= m_loopStart)
            m_loop = false;
    }

    qint64 readData(char *data, qint64 maxlen) override
    {
        const int devCh = m_fmt.channelCount();
        const int bps = m_fmt.bytesPerSample();
        const int bpf = devCh * bps;
        const qint64 frames = maxlen / bpf;
        const int srcCh = m_src->channels();
        const int64_t n = m_src->frames();
        qint64 written = 0;
        float pk[2] = {m_peak[0].load(), m_peak[1].load()};
        for (; written < frames; ++written) {
            if (m_loop && m_pos >= double(m_loopEnd))
                m_pos = double(m_loopStart) + (m_pos - double(m_loopEnd));
            if (!m_loop && m_pos >= m_end) {
                m_finished = true;
                break;
            }
            const int64_t i0 = int64_t(m_pos);
            const float t = float(m_pos - double(i0));
            char *out = data + written * bpf;
            for (int c = 0; c < devCh; ++c) {
                float v = 0;
                if (srcCh > 0 && (c < srcCh || srcCh == 1)) {
                    const float *x = m_src->channel(srcCh == 1 ? 0 : c);
                    const float a = i0 < n ? x[i0] : 0.0f;
                    const float b = i0 + 1 < n ? x[i0 + 1] : a;
                    v = a + (b - a) * t;
                }
                if (c < 2)
                    pk[c] = std::max(pk[c], std::fabs(v));
                writeSample(out + c * bps, m_fmt.sampleFormat(), v);
            }
            m_pos += m_ratio;
        }
        m_peak[0] = pk[0];
        m_peak[1] = devCh > 1 ? pk[1] : pk[0];
        m_readPos = m_pos;
        return written * bpf;
    }
    qint64 writeData(const char *, qint64) override { return -1; }
    bool isSequential() const override { return true; }
    qint64 bytesAvailable() const override { return m_finished ? 0 : (1 << 16) + QIODevice::bytesAvailable(); }

    // Where playback is audible, given how many device bytes are still queued.
    int64_t heard(qint64 queuedBytes) const
    {
        const int bpf = m_fmt.channelCount() * m_fmt.bytesPerSample();
        double p = m_readPos.load() - double(queuedBytes / std::max(1, bpf)) * m_ratio;
        if (m_loop && p < double(m_loopStart))
            p += double(m_loopEnd - m_loopStart);
        return int64_t(std::max(0.0, p));
    }
    bool finished() const { return m_finished; }
    void takePeaks(float &l, float &r)
    {
        l = m_peak[0].exchange(0.0f);
        r = m_peak[1].exchange(0.0f);
    }

private:
    const AudioBuffer *m_src;
    QAudioFormat m_fmt;
    bool m_loop;
    int64_t m_loopStart, m_loopEnd;
    double m_ratio = 1, m_pos = 0, m_end = 0;
    std::atomic<double> m_readPos{0};
    std::atomic<float> m_peak[2] = {{0.0f}, {0.0f}};
    std::atomic_bool m_finished{false};
};

AudioEngine::AudioEngine(QObject *parent) : QObject(parent), m_timer(new QTimer(this))
{
    m_timer->setInterval(30);
    connect(m_timer, &QTimer::timeout, this, &AudioEngine::onTick);
}

AudioEngine::~AudioEngine()
{
    stop();
    if (m_source)
        m_source->stop();
}

bool AudioEngine::play(const AudioBuffer *source, int64_t from, int64_t stopAt, bool loop, int64_t loopStart,
                       int64_t loopEnd)
{
    stop();
    if (!source || source->isEmpty()) {
        m_error = tr("Nothing to play");
        return false;
    }
    const QAudioDevice dev = QMediaDevices::defaultAudioOutput();
    if (dev.isNull()) {
        m_error = tr("No audio output device found");
        return false;
    }
    QAudioFormat fmt;
    fmt.setSampleRate(source->sampleRate());
    fmt.setChannelCount(std::min(2, source->channels()));
    fmt.setSampleFormat(QAudioFormat::Float);
    if (!dev.isFormatSupported(fmt)) {
        QAudioFormat pref = dev.preferredFormat();
        fmt.setSampleFormat(pref.sampleFormat());
        if (!dev.isFormatSupported(fmt)) {
            fmt.setSampleRate(pref.sampleRate());
            if (!dev.isFormatSupported(fmt))
                fmt = pref;
        }
    }
    if (from >= source->frames() && !loop)
        from = 0;
    m_device = std::make_unique<PlaybackDevice>(source, fmt, from, stopAt, loop, loopStart, loopEnd);
    m_device->open(QIODevice::ReadOnly);
    m_sink = std::make_unique<QAudioSink>(dev, fmt);
    m_sink->setBufferSize(fmt.bytesForDuration(80000)); // 80 ms keeps the playhead tight
    m_sink->start(m_device.get());
    if (m_sink->error() != QAudio::NoError) {
        m_error = tr("Could not open the audio output (error %1)").arg(int(m_sink->error()));
        stop();
        return false;
    }
    m_timer->start();
    return true;
}

bool AudioEngine::playCopy(const AudioBuffer &copy, int64_t from, bool loop)
{
    stop();
    m_previewCopy = copy;
    from = std::clamp<int64_t>(from, 0, std::max<int64_t>(0, copy.frames() - 1));
    return play(&m_previewCopy, from, 0, loop, 0, copy.frames());
}

void AudioEngine::stop()
{
    const bool wasPlaying = m_sink != nullptr;
    if (m_sink) {
        m_sink->stop();
        m_sink.reset();
    }
    m_device.reset();
    if (!m_source)
        m_timer->stop();
    if (wasPlaying) {
        emit levels(0, 0);
        emit playbackStopped();
    }
}

bool AudioEngine::isPlaying() const
{
    return m_sink != nullptr;
}

int64_t AudioEngine::position() const
{
    if (!m_sink || !m_device)
        return 0;
    return m_device->heard(m_sink->bufferSize() - m_sink->bytesFree());
}

void AudioEngine::onTick()
{
    if (m_sink && m_device) {
        float l, r;
        m_device->takePeaks(l, r);
        emit levels(l, r);
        emit positionChanged(position());
        if (m_device->finished() && (m_sink->state() == QAudio::IdleState || m_sink->bytesFree() >= m_sink->bufferSize()))
            stop();
    }
    if (m_source) {
        emit levels(m_recPeak[0], m_recPeak[1]);
        m_recPeak[0] = m_recPeak[1] = 0;
        emit recordingProgress(recordedSeconds());
    }
}

bool AudioEngine::startRecording(int preferredRate, int preferredChannels)
{
    stop();
    const QAudioDevice dev = QMediaDevices::defaultAudioInput();
    if (dev.isNull()) {
        m_error = tr("No audio input device found");
        return false;
    }
    QAudioFormat fmt;
    fmt.setSampleRate(preferredRate > 0 ? preferredRate : 48000);
    fmt.setChannelCount(std::clamp(preferredChannels, 1, 2));
    fmt.setSampleFormat(QAudioFormat::Float);
    if (!dev.isFormatSupported(fmt)) {
        const QAudioFormat pref = dev.preferredFormat();
        fmt.setSampleFormat(pref.sampleFormat());
        if (!dev.isFormatSupported(fmt))
            fmt = pref;
    }
    m_recFormat = fmt;
    m_recData.assign(size_t(fmt.channelCount()), {});
    m_source = std::make_unique<QAudioSource>(dev, fmt);
    m_recIo = m_source->start();
    if (!m_recIo) {
        m_error = tr("Could not open the audio input");
        m_source.reset();
        return false;
    }
    connect(m_recIo, &QIODevice::readyRead, this, &AudioEngine::onRecordReady);
    m_timer->start();
    return true;
}

void AudioEngine::onRecordReady()
{
    if (!m_recIo)
        return;
    const QByteArray data = m_recIo->readAll();
    const int ch = m_recFormat.channelCount();
    const int bps = m_recFormat.bytesPerSample();
    const qint64 frames = data.size() / (ch * bps);
    const char *p = data.constData();
    for (qint64 i = 0; i < frames; ++i)
        for (int c = 0; c < ch; ++c) {
            const float v = readSample(p + (i * ch + c) * bps, m_recFormat.sampleFormat());
            m_recData[size_t(c)].push_back(v);
            if (c < 2)
                m_recPeak[c] = std::max(m_recPeak[c], std::fabs(v));
        }
    if (ch == 1)
        m_recPeak[1] = m_recPeak[0];
}

AudioBuffer AudioEngine::stopRecording()
{
    AudioBuffer out;
    if (!m_source)
        return out;
    onRecordReady();
    m_source->stop();
    m_source.reset();
    m_timer->stop();
    out = AudioBuffer(int(m_recData.size()), 0, m_recFormat.sampleRate());
    for (size_t c = 0; c < m_recData.size(); ++c)
        out.channelVector(int(c)) = std::move(m_recData[c]);
    m_recData.clear();
    emit levels(0, 0);
    return out;
}

double AudioEngine::recordedSeconds() const
{
    if (m_recData.empty() || m_recFormat.sampleRate() <= 0)
        return 0;
    return double(m_recData[0].size()) / m_recFormat.sampleRate();
}
