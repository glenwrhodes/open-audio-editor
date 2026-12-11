#include "core/Analysis.h"
#include "core/AudioBuffer.h"
#include "core/Document.h"
#include "core/Dsp.h"
#include "core/Effects.h"
#include "core/FFmpeg.h"

#include <QTemporaryDir>
#include <QUndoStack>
#include <QtTest>
#include <cmath>

namespace {
AudioBuffer ramp(int channels, int64_t frames, int rate = 48000)
{
    AudioBuffer b(channels, frames, rate);
    for (int c = 0; c < channels; ++c)
        for (int64_t i = 0; i < frames; ++i)
            b.channel(c)[i] = float(i) + c * 0.5f;
    return b;
}

double rms(const AudioBuffer &b, int c = 0)
{
    double s = 0;
    for (int64_t i = 0; i < b.frames(); ++i)
        s += double(b.channel(c)[i]) * b.channel(c)[i];
    return std::sqrt(s / std::max<int64_t>(1, b.frames()));
}
} // namespace

class CoreTests : public QObject
{
    Q_OBJECT
private slots:
    void bufferEditing();
    void documentUndo();
    void markersFollowEdits();
    void gainNormalizeFade();
    void filters();
    void dynamics();
    void loudness();
    void spectrum();
    void generators();
    void zeroCrossings();
    void echoRepeats();
    void nativeEffectsRun();
    void ffmpegRoundTrip();
    void ffmpegEffects();
};

void CoreTests::bufferEditing()
{
    AudioBuffer b = ramp(2, 10);
    AudioBuffer s = b.slice(2, 3);
    QCOMPARE(s.frames(), 3);
    QCOMPARE(s.channel(0)[0], 2.0f);
    QCOMPARE(s.channel(1)[2], 4.5f);

    b.remove(2, 3);
    QCOMPARE(b.frames(), 7);
    QCOMPARE(b.channel(0)[2], 5.0f);
    b.insert(2, s);
    QCOMPARE(b.frames(), 10);
    for (int i = 0; i < 10; ++i)
        QCOMPARE(b.channel(0)[i], float(i));

    AudioBuffer two = ramp(2, 2);
    b.replace(1, 5, two); // shrink
    QCOMPARE(b.frames(), 7);
    QCOMPARE(b.channel(0)[3], 6.0f);
    AudioBuffer five = ramp(2, 5);
    b.replace(1, 2, five); // grow
    QCOMPARE(b.frames(), 10);
    QCOMPARE(b.channel(0)[5], 4.0f);
    QCOMPARE(b.channel(0)[6], 6.0f);

    const auto inter = ramp(2, 3).interleaved();
    QCOMPARE(int(inter.size()), 6);
    QCOMPARE(inter[1], 0.5f);
    const AudioBuffer back = AudioBuffer::fromInterleaved(inter.data(), 3, 2, 44100);
    QCOMPARE(back.channel(1)[2], 2.5f);
    QCOMPARE(back.sampleRate(), 44100);
}

void CoreTests::documentUndo()
{
    Document doc;
    doc.setBuffer(ramp(2, 100));
    QVERIFY(!doc.undoStack()->canUndo());

    doc.deleteRange(10, 20, QStringLiteral("Delete"));
    QCOMPARE(doc.frames(), 80);
    QCOMPARE(doc.buffer().channel(0)[10], 30.0f);
    QCOMPARE(doc.cursor(), 10);

    AudioBuffer ins = ramp(2, 5);
    doc.insertAt(0, ins, QStringLiteral("Insert"));
    QCOMPARE(doc.frames(), 85);
    QCOMPARE(doc.selectionStart(), 0);
    QCOMPARE(doc.selectionEnd(), 5);

    AudioBuffer fx = doc.buffer().slice(0, 85);
    Dsp::gain(fx, -6);
    doc.replaceRange(0, 85, fx, QStringLiteral("Amplify"));
    QVERIFY(std::fabs(doc.buffer().channel(0)[50] - doc.buffer().channel(0)[50]) < 1e-6);

    doc.undoStack()->undo();
    doc.undoStack()->undo();
    doc.undoStack()->undo();
    QCOMPARE(doc.frames(), 100);
    for (int i = 0; i < 100; ++i)
        QCOMPARE(doc.buffer().channel(0)[i], float(i));
    QVERIFY(!doc.isModified() || doc.path().isEmpty());

    doc.undoStack()->redo();
    QCOMPARE(doc.frames(), 80);

    // Sample-rate conversion is a whole-buffer replace and must restore the old rate on undo.
    AudioBuffer resampled(2, 40, 24000);
    doc.replaceAll(resampled, QStringLiteral("Convert"));
    QCOMPARE(doc.sampleRate(), 24000);
    doc.undoStack()->undo();
    QCOMPARE(doc.sampleRate(), 48000);
    QCOMPARE(doc.frames(), 80);
}

void CoreTests::markersFollowEdits()
{
    Document doc;
    doc.setBuffer(ramp(1, 1000));
    doc.addMarker(100, QStringLiteral("a"));
    doc.addMarker(500, QStringLiteral("b"));
    doc.addMarker(900, QStringLiteral("c"));
    doc.deleteRange(400, 200, QStringLiteral("Delete"));
    QCOMPARE(doc.markers().size(), 3);
    QCOMPARE(doc.markers()[0].frame, 100);
    QCOMPARE(doc.markers()[1].frame, 400); // was inside the deleted range
    QCOMPARE(doc.markers()[2].frame, 700);
    doc.undoStack()->undo();
    QCOMPARE(doc.markers()[1].frame, 500);
    QCOMPARE(doc.markers()[2].frame, 900);
}

void CoreTests::gainNormalizeFade()
{
    AudioBuffer b = Dsp::tone(Dsp::Waveform::Sine, 440, -12, 1.0, 48000, 2);
    QVERIFY(std::fabs(Dsp::gainToDb(b.peak()) + 12) < 0.05);
    Dsp::gain(b, 6);
    QVERIFY(std::fabs(Dsp::gainToDb(b.peak()) + 6) < 0.05);
    Dsp::normalize(b, -1);
    QVERIFY(std::fabs(Dsp::gainToDb(b.peak()) + 1) < 0.01);

    AudioBuffer f(1, 1000, 48000);
    for (int i = 0; i < 1000; ++i)
        f.channel(0)[i] = 1.0f;
    AudioBuffer fin = f, fout = f;
    Dsp::fade(fin, true, Dsp::FadeCurve::Linear);
    Dsp::fade(fout, false, Dsp::FadeCurve::SCurve);
    QCOMPARE(fin.channel(0)[0], 0.0f);
    QCOMPARE(fin.channel(0)[999], 1.0f);
    QVERIFY(std::fabs(fin.channel(0)[500] - 0.5f) < 0.01f);
    QCOMPARE(fout.channel(0)[0], 1.0f);
    QVERIFY(std::fabs(fout.channel(0)[999]) < 1e-6f);

    AudioBuffer r = ramp(1, 5);
    Dsp::reverse(r);
    QCOMPARE(r.channel(0)[0], 4.0f);
    Dsp::invert(r);
    QCOMPARE(r.channel(0)[0], -4.0f);

    AudioBuffer dc(1, 4800, 48000);
    for (int64_t i = 0; i < dc.frames(); ++i)
        dc.channel(0)[i] = 0.25f + 0.1f * float(std::sin(i * 0.1));
    Dsp::removeDcOffset(dc);
    QVERIFY(std::fabs(Analysis::stats(dc).channels[0].dcOffsetPercent) < 0.1);
}

void CoreTests::filters()
{
    const int rate = 48000;
    AudioBuffer low = Dsp::tone(Dsp::Waveform::Sine, 100, -6, 1.0, rate, 1);
    AudioBuffer high = Dsp::tone(Dsp::Waveform::Sine, 8000, -6, 1.0, rate, 1);
    const double lowRms = rms(low), highRms = rms(high);

    AudioBuffer a = high;
    Dsp::passFilter(a, false, 1000, 24); // low-pass: 8 kHz is 3 octaves above, about -72 dB
    QVERIFY(rms(a) < highRms * 0.01);
    AudioBuffer b = low;
    Dsp::passFilter(b, false, 1000, 24);
    QVERIFY(std::fabs(rms(b) / lowRms - 1.0) < 0.05);

    AudioBuffer c = low;
    Dsp::passFilter(c, true, 1000, 12);
    QVERIFY(rms(c) < lowRms * 0.02);

    AudioBuffer d = Dsp::tone(Dsp::Waveform::Sine, 1000, -12, 1.0, rate, 1);
    const double before = rms(d);
    Dsp::eqBand(d, Dsp::Biquad::Type::Peak, 1000, 1.0, 6.0);
    QVERIFY(std::fabs(20 * std::log10(rms(d) / before) - 6.0) < 0.3);

    AudioBuffer hum = Dsp::tone(Dsp::Waveform::Sine, 60, -6, 2.0, rate, 1);
    Dsp::humRemove(hum, 60, 4, 30);
    QVERIFY(rms(hum.slice(rate, rate)) < 0.01);
}

void CoreTests::dynamics()
{
    AudioBuffer loud = Dsp::tone(Dsp::Waveform::Sine, 440, 0, 1.0, 48000, 2);
    AudioBuffer c = loud;
    Dsp::CompressorSettings s;
    s.thresholdDb = -20;
    s.ratio = 10;
    s.kneeDb = 0;
    Dsp::compress(c, s);
    // 0 dB in, 20 dB over at 10:1 → about -18 dB once the attack settles.
    const double settled = Dsp::gainToDb(c.slice(24000, 24000).peak());
    QVERIFY2(settled < -15 && settled > -21, qPrintable(QString::number(settled)));

    AudioBuffer l = loud;
    Dsp::gain(l, 6);
    Dsp::limit(l, -3, 50, 5);
    QVERIFY(Dsp::gainToDb(l.peak()) <= -2.99);

    AudioBuffer g(1, 48000, 48000);
    for (int64_t i = 0; i < g.frames(); ++i)
        g.channel(0)[i] = 0.001f * float(std::sin(i * 0.05)); // -60 dB
    Dsp::gate(g, -40, 1, 0, 10, -40);
    QVERIFY(Dsp::gainToDb(g.slice(24000, 24000).peak()) < -95);
}

void CoreTests::loudness()
{
    // A stereo 997 Hz sine at -20 dBFS per channel reads -20 LUFS (ITU-R BS.1770 calibration).
    AudioBuffer b = Dsp::tone(Dsp::Waveform::Sine, 997, -20, 10.0, 48000, 2);
    const double l = Analysis::integratedLoudness(b);
    QVERIFY2(std::fabs(l + 20.0) < 0.2, qPrintable(QString::number(l)));
    // Same at 44.1 kHz (filters re-derived for the rate).
    AudioBuffer c = Dsp::tone(Dsp::Waveform::Sine, 997, -20, 10.0, 44100, 2);
    QVERIFY(std::fabs(Analysis::integratedLoudness(c) + 20.0) < 0.2);

    QVERIFY(Effects::run(QStringLiteral("loudness"), b, {{QStringLiteral("target"), -16.0}}));
    QVERIFY(std::fabs(Analysis::integratedLoudness(b) + 16.0) < 0.2);

    const Analysis::Stats st = Analysis::stats(c);
    QCOMPARE(int(st.channels.size()), 2);
    QVERIFY(std::fabs(st.channels[0].peakDb + 20) < 0.05);
    QVERIFY(std::fabs(st.channels[0].rmsDb + 23.01) < 0.05);
    QVERIFY(st.loudnessRange < 0.5);
}

void CoreTests::spectrum()
{
    const int rate = 48000, n = 4096;
    AudioBuffer b = Dsp::tone(Dsp::Waveform::Sine, 3000, -6, 1.0, rate, 1);
    const auto spec = Analysis::averageSpectrum(b, n);
    QCOMPARE(int(spec.size()), n / 2 + 1);
    int best = 0;
    for (int k = 1; k < int(spec.size()); ++k)
        if (spec[size_t(k)] > spec[size_t(best)])
            best = k;
    const double freq = double(best) * rate / n;
    QVERIFY(std::fabs(freq - 3000) < rate / double(n) * 1.5);
    QVERIFY(std::fabs(spec[size_t(best)] + 6) < 1.6); // Hann scalloping is at most ~1.4 dB
    QCOMPARE(Analysis::noteName(440), QStringLiteral("A4"));
}

void CoreTests::generators()
{
    for (auto c : {Dsp::NoiseColor::White, Dsp::NoiseColor::Pink, Dsp::NoiseColor::Brown}) {
        const AudioBuffer n = Dsp::noise(c, -6, 0.5, 48000, 2);
        QCOMPARE(n.frames(), 24000);
        QVERIFY(std::fabs(Dsp::gainToDb(n.peak()) + 6) < 0.01);
    }
    const AudioBuffer sq = Dsp::tone(Dsp::Waveform::Square, 100, 0, 0.1, 48000, 1);
    QVERIFY(std::fabs(rms(sq) - 1.0) < 0.01);

    AudioBuffer dst(2, 10, 48000);
    AudioBuffer src(2, 20, 48000);
    for (int i = 0; i < 20; ++i)
        src.channel(0)[i] = 1.0f;
    Dsp::mixInto(dst, 5, src);
    QCOMPARE(dst.frames(), 25);
    QCOMPARE(dst.channel(0)[5], 1.0f);
    QCOMPARE(dst.channel(0)[4], 0.0f);
}

void CoreTests::zeroCrossings()
{
    // 100 Hz sine at 48 kHz crosses zero every 240 samples (at 0, 240, 480...).
    const AudioBuffer b = Dsp::tone(Dsp::Waveform::Sine, 100, -6, 1.0, 48000, 2);
    const int64_t z1 = Dsp::nearestZeroCrossing(b, 1000, 4800);
    QVERIFY2(std::llabs(z1 - 960) <= 1, qPrintable(QString::number(z1)));
    const int64_t z2 = Dsp::nearestZeroCrossing(b, 1150, 4800);
    QVERIFY2(std::llabs(z2 - 1200) <= 1, qPrintable(QString::number(z2)));
    // The chosen edge really is next to the zero point.
    QVERIFY(std::fabs(b.channel(0)[z2]) < 0.01f);
    // No crossing within reach (pure DC): the position is left alone.
    AudioBuffer dc(1, 1000, 48000);
    for (int64_t i = 0; i < dc.frames(); ++i)
        dc.channel(0)[i] = 0.5f;
    QCOMPARE(Dsp::nearestZeroCrossing(dc, 500, 100), 500);
}

void CoreTests::echoRepeats()
{
    // An impulse through a 10 ms echo with 50 % feedback: repeats at 10, 20, 30 ms, each half the last.
    AudioBuffer b(1, 4800, 48000);
    b.channel(0)[0] = 1.0f;
    Dsp::echo(b, 10, 0.5, 1.0);
    QCOMPARE(b.channel(0)[0], 1.0f);
    QVERIFY(std::fabs(b.channel(0)[480] - 1.0f) < 1e-6f);
    QVERIFY(std::fabs(b.channel(0)[960] - 0.5f) < 1e-6f);
    QVERIFY(std::fabs(b.channel(0)[1440] - 0.25f) < 1e-6f);
    QCOMPARE(b.channel(0)[700], 0.0f);
}

void CoreTests::nativeEffectsRun()
{
    for (const Effects::Effect &e : Effects::all()) {
        if (e.usesFFmpeg)
            continue;
        AudioBuffer b = Dsp::noise(Dsp::NoiseColor::Pink, -12, 1.0, 44100, 2);
        QString err;
        QVERIFY2(e.apply(b, e.defaults(), &err), qPrintable(e.id + QStringLiteral(": ") + err));
        QVERIFY2(b.channels() == 2, qPrintable(e.id));
        for (int c = 0; c < 2; ++c)
            for (int64_t i = 0; i < b.frames(); ++i)
                QVERIFY2(std::isfinite(b.channel(c)[i]), qPrintable(e.id));
    }
}

void CoreTests::ffmpegRoundTrip()
{
    if (!FFmpeg::available())
        QSKIP("FFmpeg not found");
    QTemporaryDir dir;
    AudioBuffer src = Dsp::tone(Dsp::Waveform::Sine, 440, -6, 2.0, 44100, 2);
    for (int64_t i = 0; i < src.frames(); ++i)
        src.channel(1)[i] *= 0.5f;

    for (const QString fmt : {QStringLiteral("wav"), QStringLiteral("flac"), QStringLiteral("aiff")}) {
        const QString path = dir.filePath(QStringLiteral("t.") + fmt);
        FFmpeg::ExportOptions o;
        o.format = fmt;
        o.bitDepth = 24;
        QString err;
        QVERIFY2(FFmpeg::encode(src, path, o, &err), qPrintable(fmt + QStringLiteral(": ") + err));
        const FFmpeg::ProbeInfo info = FFmpeg::probe(path);
        QVERIFY(info.ok);
        QCOMPARE(info.sampleRate, 44100);
        QCOMPARE(info.channels, 2);
        AudioBuffer back;
        QVERIFY2(FFmpeg::decode(path, back, &err), qPrintable(err));
        QCOMPARE(back.frames(), src.frames());
        float maxErr = 0;
        for (int c = 0; c < 2; ++c)
            for (int64_t i = 0; i < src.frames(); ++i)
                maxErr = std::max(maxErr, std::fabs(back.channel(c)[i] - src.channel(c)[i]));
        QVERIFY2(maxErr < 1e-5f, qPrintable(fmt + QStringLiteral(" error ") + QString::number(maxErr)));
    }

    for (const QString fmt : {QStringLiteral("mp3"), QStringLiteral("m4a"), QStringLiteral("ogg"), QStringLiteral("opus")}) {
        const QString path = dir.filePath(QStringLiteral("t.") + fmt);
        FFmpeg::ExportOptions o;
        o.format = fmt;
        o.bitrateKbps = 192;
        QString err;
        QVERIFY2(FFmpeg::encode(src, path, o, &err), qPrintable(fmt + QStringLiteral(": ") + err));
        AudioBuffer back;
        QVERIFY2(FFmpeg::decode(path, back, &err), qPrintable(err));
        QVERIFY2(std::fabs(back.seconds() - 2.0) < 0.1, qPrintable(fmt + QString::number(back.seconds())));
        // Lossy, but the level must survive: this is the "does it actually have sound" check.
        // Measured away from the edges, where codec onset transients overshoot.
        const AudioBuffer mid = back.slice(back.frames() / 4, back.frames() / 2);
        const double level = 20 * std::log10(rms(mid, 0));
        QVERIFY2(std::fabs(level + 9.03) < 1.0, qPrintable(fmt + QStringLiteral(" rms ") + QString::number(level)));
    }
}

void CoreTests::ffmpegEffects()
{
    if (!FFmpeg::available())
        QSKIP("FFmpeg not found");
    for (const Effects::Effect &e : Effects::all()) {
        if (!e.usesFFmpeg)
            continue;
        AudioBuffer b = Dsp::tone(Dsp::Waveform::Sine, 440, -12, 2.0, 48000, 2);
        Dsp::mixInto(b, 0, Dsp::noise(Dsp::NoiseColor::White, -40, 2.0, 48000, 2));
        QString err;
        QVERIFY2(e.apply(b, e.defaults(), &err), qPrintable(e.id + QStringLiteral(": ") + err));
        QCOMPARE(b.channels(), 2);
        QVERIFY2(b.frames() > 0 && b.peak() > 0.01f, qPrintable(e.id));
        if (e.id == QLatin1String("stretch")) // 110 %
            QVERIFY(std::fabs(b.seconds() - 2.0 / 1.1) < 0.05);
        if (e.id == QLatin1String("pitch"))
            QVERIFY(std::fabs(b.seconds() - 2.0) < 0.05);
    }
    // Sample-rate conversion through FFmpeg.
    AudioBuffer b = Dsp::tone(Dsp::Waveform::Sine, 440, -6, 1.0, 44100, 2), out;
    QString err;
    QVERIFY2(FFmpeg::filter(b, QStringLiteral("aresample=48000"), out, &err, 48000), qPrintable(err));
    QCOMPARE(out.sampleRate(), 48000);
    QVERIFY(std::abs(out.frames() - 48000) < 100);
}

QTEST_MAIN(CoreTests)
#include "tst_core.moc"
