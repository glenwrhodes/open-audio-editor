#include "Effects.h"

#include "Analysis.h"
#include "Dsp.h"
#include "FFmpeg.h"

#include <QObject>
#include <cmath>

namespace Effects {

namespace {

Param num(const QString &key, const QString &label, double min, double max, double def, double step = 1,
          int decimals = 0, const QString &suffix = {})
{
    Param p;
    p.key = key;
    p.label = label;
    p.min = min;
    p.max = max;
    p.def = def;
    p.step = step;
    p.decimals = decimals;
    p.suffix = suffix;
    return p;
}

Param choice(const QString &key, const QString &label, const QStringList &choices, int def = 0)
{
    Param p;
    p.key = key;
    p.label = label;
    p.kind = Param::Kind::Choice;
    p.choices = choices;
    p.min = 0;
    p.max = choices.size() - 1;
    p.def = def;
    return p;
}

Param toggle(const QString &key, const QString &label, bool def)
{
    Param p;
    p.key = key;
    p.label = label;
    p.kind = Param::Kind::Toggle;
    p.def = def ? 1 : 0;
    return p;
}

bool viaFFmpeg(AudioBuffer &b, const QString &graph, QString *err)
{
    AudioBuffer out;
    if (!FFmpeg::filter(b, graph, out, err))
        return false;
    b = std::move(out);
    return true;
}

QString atempoChain(double f)
{
    QStringList parts;
    while (f > 2.0) {
        parts << QStringLiteral("atempo=2.0");
        f /= 2.0;
    }
    while (f < 0.5) {
        parts << QStringLiteral("atempo=0.5");
        f /= 0.5;
    }
    parts << QStringLiteral("atempo=%1").arg(f, 0, 'f', 6);
    return parts.join(QLatin1Char(','));
}

const QStringList kCurves = {QObject::tr("Linear"), QObject::tr("Logarithmic"), QObject::tr("Exponential"),
                             QObject::tr("S-curve")};

QList<Effect> build()
{
    QList<Effect> list;
    const QString amp = QObject::tr("Amplitude");
    const QString dyn = QObject::tr("Dynamics");
    const QString flt = QObject::tr("Filter and EQ");
    const QString rst = QObject::tr("Noise Reduction / Restoration");
    const QString tp = QObject::tr("Time and Pitch");
    const QString dly = QObject::tr("Delay and Modulation");
    const QString rev = QObject::tr("Reverb");
    const QString spc = QObject::tr("Special");

    // ------------------------------------------------------------ amplitude
    list << Effect{QStringLiteral("amplify"), QObject::tr("Amplify"), amp,
                   QObject::tr("Raise or lower the level by a fixed amount."),
                   {num(QStringLiteral("gain"), QObject::tr("Gain"), -48, 48, 3, 0.5, 1, QStringLiteral(" dB"))},
                   [](AudioBuffer &b, const Values &v, QString *) {
                       Dsp::gain(b, v.value(QStringLiteral("gain")));
                       return true;
                   }};
    list << Effect{QStringLiteral("normalize"), QObject::tr("Normalize"), amp,
                   QObject::tr("Scale so the loudest sample reaches the target peak."),
                   {num(QStringLiteral("target"), QObject::tr("Peak"), -40, 0, -1, 0.1, 1, QStringLiteral(" dBFS")),
                    toggle(QStringLiteral("perChannel"), QObject::tr("Normalize each channel on its own"), false)},
                   [](AudioBuffer &b, const Values &v, QString *) {
                       Dsp::normalize(b, v.value(QStringLiteral("target")), v.value(QStringLiteral("perChannel")) > 0.5);
                       return true;
                   }};
    list << Effect{QStringLiteral("loudness"), QObject::tr("Match Loudness"), amp,
                   QObject::tr("Bring the integrated loudness (ITU-R BS.1770) to a target, limiting peaks "
                               "above the ceiling. -14 LUFS suits streaming music, -16 podcasts, -23 broadcast."),
                   {num(QStringLiteral("target"), QObject::tr("Target loudness"), -40, -5, -16, 0.5, 1,
                        QStringLiteral(" LUFS")),
                    num(QStringLiteral("ceiling"), QObject::tr("Peak ceiling"), -12, 0, -1, 0.1, 1,
                        QStringLiteral(" dBFS"))},
                   [](AudioBuffer &b, const Values &v, QString *err) {
                       const double current = Analysis::integratedLoudness(b);
                       if (current <= -70) {
                           if (err)
                               *err = QObject::tr("The audio is too quiet or too short (under 0.4 s) to measure.");
                           return false;
                       }
                       Dsp::gain(b, v.value(QStringLiteral("target")) - current);
                       const double ceiling = v.value(QStringLiteral("ceiling"));
                       if (Dsp::gainToDb(b.peak()) > ceiling)
                           Dsp::limit(b, ceiling, 80, 5);
                       return true;
                   }};
    list << Effect{QStringLiteral("fadein"), QObject::tr("Fade In"), amp,
                   QObject::tr("Fade up from silence across the selection."),
                   {choice(QStringLiteral("curve"), QObject::tr("Curve"), kCurves, 0)},
                   [](AudioBuffer &b, const Values &v, QString *) {
                       Dsp::fade(b, true, Dsp::FadeCurve(int(v.value(QStringLiteral("curve")))));
                       return true;
                   }};
    list << Effect{QStringLiteral("fadeout"), QObject::tr("Fade Out"), amp,
                   QObject::tr("Fade down to silence across the selection."),
                   {choice(QStringLiteral("curve"), QObject::tr("Curve"), kCurves, 0)},
                   [](AudioBuffer &b, const Values &v, QString *) {
                       Dsp::fade(b, false, Dsp::FadeCurve(int(v.value(QStringLiteral("curve")))));
                       return true;
                   }};

    // ------------------------------------------------------------ dynamics
    list << Effect{QStringLiteral("compressor"), QObject::tr("Dynamics Compressor"), dyn,
                   QObject::tr("Reduce the level of everything above the threshold."),
                   {num(QStringLiteral("threshold"), QObject::tr("Threshold"), -60, 0, -20, 0.5, 1,
                        QStringLiteral(" dB")),
                    num(QStringLiteral("ratio"), QObject::tr("Ratio"), 1, 30, 4, 0.5, 1, QStringLiteral(":1")),
                    num(QStringLiteral("attack"), QObject::tr("Attack"), 0.1, 200, 10, 0.5, 1, QStringLiteral(" ms")),
                    num(QStringLiteral("release"), QObject::tr("Release"), 5, 2000, 100, 5, 0, QStringLiteral(" ms")),
                    num(QStringLiteral("knee"), QObject::tr("Knee"), 0, 24, 6, 0.5, 1, QStringLiteral(" dB")),
                    num(QStringLiteral("makeup"), QObject::tr("Make-up gain"), 0, 30, 0, 0.5, 1,
                        QStringLiteral(" dB"))},
                   [](AudioBuffer &b, const Values &v, QString *) {
                       Dsp::CompressorSettings s;
                       s.thresholdDb = v.value(QStringLiteral("threshold"));
                       s.ratio = v.value(QStringLiteral("ratio"));
                       s.attackMs = v.value(QStringLiteral("attack"));
                       s.releaseMs = v.value(QStringLiteral("release"));
                       s.kneeDb = v.value(QStringLiteral("knee"));
                       s.makeupDb = v.value(QStringLiteral("makeup"));
                       Dsp::compress(b, s);
                       return true;
                   }};
    list << Effect{QStringLiteral("limiter"), QObject::tr("Hard Limiter"), dyn,
                   QObject::tr("Stop peaks going above the ceiling, with look-ahead so it never clips."),
                   {num(QStringLiteral("ceiling"), QObject::tr("Ceiling"), -24, 0, -1, 0.1, 1, QStringLiteral(" dBFS")),
                    num(QStringLiteral("input"), QObject::tr("Input boost"), 0, 24, 0, 0.5, 1, QStringLiteral(" dB")),
                    num(QStringLiteral("release"), QObject::tr("Release"), 5, 1000, 80, 5, 0, QStringLiteral(" ms")),
                    num(QStringLiteral("lookahead"), QObject::tr("Look-ahead"), 1, 20, 5, 0.5, 1,
                        QStringLiteral(" ms"))},
                   [](AudioBuffer &b, const Values &v, QString *) {
                       Dsp::gain(b, v.value(QStringLiteral("input")));
                       Dsp::limit(b, v.value(QStringLiteral("ceiling")), v.value(QStringLiteral("release")),
                                  v.value(QStringLiteral("lookahead")));
                       return true;
                   }};
    list << Effect{QStringLiteral("gate"), QObject::tr("Noise Gate"), dyn,
                   QObject::tr("Turn the level down whenever the audio falls below the threshold."),
                   {num(QStringLiteral("threshold"), QObject::tr("Threshold"), -90, 0, -45, 0.5, 1, QStringLiteral(" dB")),
                    num(QStringLiteral("attack"), QObject::tr("Attack"), 0.1, 100, 2, 0.5, 1, QStringLiteral(" ms")),
                    num(QStringLiteral("hold"), QObject::tr("Hold"), 0, 1000, 50, 5, 0, QStringLiteral(" ms")),
                    num(QStringLiteral("release"), QObject::tr("Release"), 5, 2000, 150, 5, 0, QStringLiteral(" ms")),
                    num(QStringLiteral("floor"), QObject::tr("Reduce by"), -90, 0, -40, 1, 0, QStringLiteral(" dB"))},
                   [](AudioBuffer &b, const Values &v, QString *) {
                       Dsp::gate(b, v.value(QStringLiteral("threshold")), v.value(QStringLiteral("attack")),
                                 v.value(QStringLiteral("hold")), v.value(QStringLiteral("release")),
                                 v.value(QStringLiteral("floor")));
                       return true;
                   }};

    // ------------------------------------------------------------ filter and EQ
    const QStringList slopes = {QStringLiteral("12 dB/oct"), QStringLiteral("24 dB/oct"), QStringLiteral("48 dB/oct")};
    list << Effect{QStringLiteral("highpass"), QObject::tr("High-Pass Filter"), flt,
                   QObject::tr("Remove rumble and low frequencies below the cutoff."),
                   {num(QStringLiteral("freq"), QObject::tr("Cutoff"), 10, 2000, 80, 1, 0, QStringLiteral(" Hz")),
                    choice(QStringLiteral("slope"), QObject::tr("Slope"), slopes, 1)},
                   [](AudioBuffer &b, const Values &v, QString *) {
                       static const int s[] = {12, 24, 48};
                       Dsp::passFilter(b, true, v.value(QStringLiteral("freq")), s[int(v.value(QStringLiteral("slope")))]);
                       return true;
                   }};
    list << Effect{QStringLiteral("lowpass"), QObject::tr("Low-Pass Filter"), flt,
                   QObject::tr("Remove hiss and high frequencies above the cutoff."),
                   {num(QStringLiteral("freq"), QObject::tr("Cutoff"), 200, 22000, 12000, 10, 0, QStringLiteral(" Hz")),
                    choice(QStringLiteral("slope"), QObject::tr("Slope"), slopes, 1)},
                   [](AudioBuffer &b, const Values &v, QString *) {
                       static const int s[] = {12, 24, 48};
                       Dsp::passFilter(b, false, v.value(QStringLiteral("freq")), s[int(v.value(QStringLiteral("slope")))]);
                       return true;
                   }};
    list << Effect{QStringLiteral("eqband"), QObject::tr("Parametric EQ Band"), flt,
                   QObject::tr("Boost or cut one band: a bell, a shelf or a notch."),
                   {choice(QStringLiteral("type"), QObject::tr("Type"),
                           {QObject::tr("Bell"), QObject::tr("Low shelf"), QObject::tr("High shelf"), QObject::tr("Notch")}, 0),
                    num(QStringLiteral("freq"), QObject::tr("Frequency"), 20, 20000, 1000, 1, 0, QStringLiteral(" Hz")),
                    num(QStringLiteral("gain"), QObject::tr("Gain"), -24, 24, 3, 0.5, 1, QStringLiteral(" dB")),
                    num(QStringLiteral("q"), QObject::tr("Q"), 0.1, 20, 1, 0.1, 2)},
                   [](AudioBuffer &b, const Values &v, QString *) {
                       static const Dsp::Biquad::Type t[] = {Dsp::Biquad::Type::Peak, Dsp::Biquad::Type::LowShelf,
                                                             Dsp::Biquad::Type::HighShelf, Dsp::Biquad::Type::Notch};
                       Dsp::eqBand(b, t[int(v.value(QStringLiteral("type")))], v.value(QStringLiteral("freq")),
                                   v.value(QStringLiteral("q")), v.value(QStringLiteral("gain")));
                       return true;
                   }};
    {
        Effect g{QStringLiteral("graphiceq"), QObject::tr("Graphic Equalizer (10 bands)"), flt,
                 QObject::tr("Boost or cut ten octave bands from 31 Hz to 16 kHz."), {},
                 [](AudioBuffer &b, const Values &v, QString *) {
                     std::array<double, 10> gains{};
                     for (size_t i = 0; i < gains.size(); ++i)
                         gains[i] = v.value(QStringLiteral("b%1").arg(i));
                     Dsp::graphicEq(b, gains);
                     return true;
                 }};
        for (size_t i = 0; i < Dsp::kGraphicEqBands.size(); ++i) {
            const double f = Dsp::kGraphicEqBands[i];
            const QString label = f >= 1000 ? QStringLiteral("%1 kHz").arg(f / 1000.0) : QStringLiteral("%1 Hz").arg(f);
            g.params << num(QStringLiteral("b%1").arg(i), label, -12, 12, 0, 0.5, 1, QStringLiteral(" dB"));
        }
        list << g;
    }

    // ------------------------------------------------------------ restoration
    list << Effect{QStringLiteral("denoise"), QObject::tr("Noise Reduction"), rst,
                   QObject::tr("Reduce steady background noise (hiss, fans, room tone). The noise floor is "
                               "tracked automatically."),
                   {num(QStringLiteral("reduction"), QObject::tr("Reduce noise by"), 1, 60, 12, 1, 0, QStringLiteral(" dB")),
                    num(QStringLiteral("floor"), QObject::tr("Noise floor"), -80, -20, -50, 1, 0, QStringLiteral(" dB")),
                    toggle(QStringLiteral("track"), QObject::tr("Track the noise floor as it changes"), true)},
                   [](AudioBuffer &b, const Values &v, QString *err) {
                       return viaFFmpeg(b,
                                        QStringLiteral("afftdn=nr=%1:nf=%2:tn=%3")
                                            .arg(v.value(QStringLiteral("reduction")))
                                            .arg(v.value(QStringLiteral("floor")))
                                            .arg(v.value(QStringLiteral("track")) > 0.5 ? 1 : 0),
                                        err);
                   },
                   true};
    list << Effect{QStringLiteral("declick"), QObject::tr("Click/Pop Remover"), rst,
                   QObject::tr("Find and repair clicks, pops and crackle (vinyl, mouth clicks)."),
                   {num(QStringLiteral("threshold"), QObject::tr("Sensitivity"), 1, 100, 2, 1, 0),
                    num(QStringLiteral("window"), QObject::tr("Window"), 10, 100, 55, 1, 0, QStringLiteral(" ms"))},
                   [](AudioBuffer &b, const Values &v, QString *err) {
                       return viaFFmpeg(b,
                                        QStringLiteral("adeclick=w=%1:t=%2")
                                            .arg(v.value(QStringLiteral("window")))
                                            .arg(v.value(QStringLiteral("threshold"))),
                                        err);
                   },
                   true};
    list << Effect{QStringLiteral("declip"), QObject::tr("DeClipper"), rst,
                   QObject::tr("Rebuild waveform peaks that were cut off by clipping."),
                   {num(QStringLiteral("window"), QObject::tr("Window"), 10, 100, 55, 1, 0, QStringLiteral(" ms"))},
                   [](AudioBuffer &b, const Values &v, QString *err) {
                       return viaFFmpeg(b, QStringLiteral("adeclip=w=%1").arg(v.value(QStringLiteral("window"))), err);
                   },
                   true};
    list << Effect{QStringLiteral("deesser"), QObject::tr("DeEsser"), rst,
                   QObject::tr("Tame harsh 's' and 'sh' sounds in speech and vocals."),
                   {num(QStringLiteral("intensity"), QObject::tr("Intensity"), 0, 100, 50, 1, 0, QStringLiteral(" %")),
                    num(QStringLiteral("max"), QObject::tr("Maximum reduction"), 0, 100, 50, 1, 0, QStringLiteral(" %")),
                    num(QStringLiteral("freq"), QObject::tr("Frequency focus"), 0, 100, 50, 1, 0, QStringLiteral(" %"))},
                   [](AudioBuffer &b, const Values &v, QString *err) {
                       return viaFFmpeg(b,
                                        QStringLiteral("deesser=i=%1:m=%2:f=%3")
                                            .arg(v.value(QStringLiteral("intensity")) / 100.0)
                                            .arg(v.value(QStringLiteral("max")) / 100.0)
                                            .arg(v.value(QStringLiteral("freq")) / 100.0),
                                        err);
                   },
                   true};
    list << Effect{QStringLiteral("hum"), QObject::tr("Hum Remover"), rst,
                   QObject::tr("Notch out mains hum and its harmonics."),
                   {choice(QStringLiteral("base"), QObject::tr("Mains frequency"),
                           {QStringLiteral("60 Hz (North America)"), QStringLiteral("50 Hz (Europe, Asia)")}, 0),
                    num(QStringLiteral("harmonics"), QObject::tr("Harmonics"), 1, 20, 8, 1, 0),
                    num(QStringLiteral("q"), QObject::tr("Narrowness (Q)"), 5, 100, 30, 1, 0)},
                   [](AudioBuffer &b, const Values &v, QString *) {
                       Dsp::humRemove(b, v.value(QStringLiteral("base")) > 0.5 ? 50 : 60,
                                      int(v.value(QStringLiteral("harmonics"))), v.value(QStringLiteral("q")));
                       return true;
                   }};
    list << Effect{QStringLiteral("dc"), QObject::tr("Remove DC Offset"), rst,
                   QObject::tr("Centre the waveform on zero."), {},
                   [](AudioBuffer &b, const Values &, QString *) {
                       Dsp::removeDcOffset(b);
                       return true;
                   }};

    // ------------------------------------------------------------ time and pitch
    list << Effect{QStringLiteral("stretch"), QObject::tr("Stretch (keep pitch)"), tp,
                   QObject::tr("Change the length without changing the pitch."),
                   {num(QStringLiteral("tempo"), QObject::tr("Speed"), 25, 400, 110, 1, 0, QStringLiteral(" %"))},
                   [](AudioBuffer &b, const Values &v, QString *err) {
                       return viaFFmpeg(b, atempoChain(v.value(QStringLiteral("tempo")) / 100.0), err);
                   },
                   true, true};
    list << Effect{QStringLiteral("pitch"), QObject::tr("Pitch Shift (keep length)"), tp,
                   QObject::tr("Change the pitch without changing the length."),
                   {num(QStringLiteral("semitones"), QObject::tr("Pitch"), -24, 24, 2, 0.5, 1, QObject::tr(" semitones"))},
                   [](AudioBuffer &b, const Values &v, QString *err) {
                       const int rate = b.sampleRate();
                       const double f = std::pow(2.0, v.value(QStringLiteral("semitones")) / 12.0);
                       const int newRate = int(std::lround(rate * f));
                       const double actual = double(newRate) / rate;
                       return viaFFmpeg(b,
                                        QStringLiteral("asetrate=%1,aresample=%2,%3")
                                            .arg(newRate)
                                            .arg(rate)
                                            .arg(atempoChain(1.0 / actual)),
                                        err);
                   },
                   true, true};
    list << Effect{QStringLiteral("speed"), QObject::tr("Speed (pitch follows)"), tp,
                   QObject::tr("Play faster or slower like changing tape speed: the pitch moves with it."),
                   {num(QStringLiteral("speed"), QObject::tr("Speed"), 25, 400, 110, 1, 0, QStringLiteral(" %"))},
                   [](AudioBuffer &b, const Values &v, QString *err) {
                       const int rate = b.sampleRate();
                       const int newRate = int(std::lround(rate * v.value(QStringLiteral("speed")) / 100.0));
                       return viaFFmpeg(b, QStringLiteral("asetrate=%1,aresample=%2").arg(newRate).arg(rate), err);
                   },
                   true, true};

    // ------------------------------------------------------------ delay and modulation
    list << Effect{QStringLiteral("echo"), QObject::tr("Echo"), dly, QObject::tr("Repeating delayed copies."),
                   {num(QStringLiteral("delay"), QObject::tr("Delay"), 10, 2000, 300, 10, 0, QStringLiteral(" ms")),
                    num(QStringLiteral("decay"), QObject::tr("Echo level"), 1, 95, 40, 1, 0, QStringLiteral(" %")),
                    num(QStringLiteral("out"), QObject::tr("Output level"), 10, 100, 80, 1, 0, QStringLiteral(" %"))},
                   [](AudioBuffer &b, const Values &v, QString *err) {
                       return viaFFmpeg(b,
                                        QStringLiteral("aecho=1.0:%1:%2:%3")
                                            .arg(v.value(QStringLiteral("out")) / 100.0)
                                            .arg(v.value(QStringLiteral("delay")))
                                            .arg(v.value(QStringLiteral("decay")) / 100.0),
                                        err);
                   },
                   true};
    list << Effect{QStringLiteral("chorus"), QObject::tr("Chorus"), dly,
                   QObject::tr("Thicken the sound with slightly detuned, delayed copies."),
                   {num(QStringLiteral("delay"), QObject::tr("Delay"), 10, 100, 45, 1, 0, QStringLiteral(" ms")),
                    num(QStringLiteral("decay"), QObject::tr("Voice level"), 5, 100, 40, 1, 0, QStringLiteral(" %")),
                    num(QStringLiteral("speed"), QObject::tr("Speed"), 0.1, 5, 0.25, 0.05, 2, QStringLiteral(" Hz")),
                    num(QStringLiteral("depth"), QObject::tr("Depth"), 0.1, 10, 2, 0.1, 1, QStringLiteral(" ms"))},
                   [](AudioBuffer &b, const Values &v, QString *err) {
                       return viaFFmpeg(b,
                                        QStringLiteral("chorus=0.7:0.9:%1:%2:%3:%4")
                                            .arg(v.value(QStringLiteral("delay")))
                                            .arg(v.value(QStringLiteral("decay")) / 100.0)
                                            .arg(v.value(QStringLiteral("speed")))
                                            .arg(v.value(QStringLiteral("depth"))),
                                        err);
                   },
                   true};
    list << Effect{QStringLiteral("flanger"), QObject::tr("Flanger"), dly, QObject::tr("Sweeping jet-plane comb filter."),
                   {num(QStringLiteral("delay"), QObject::tr("Base delay"), 0, 30, 0, 0.5, 1, QStringLiteral(" ms")),
                    num(QStringLiteral("depth"), QObject::tr("Depth"), 0, 10, 2, 0.5, 1, QStringLiteral(" ms")),
                    num(QStringLiteral("regen"), QObject::tr("Feedback"), -95, 95, 0, 1, 0, QStringLiteral(" %")),
                    num(QStringLiteral("speed"), QObject::tr("Speed"), 0.1, 10, 0.5, 0.1, 1, QStringLiteral(" Hz"))},
                   [](AudioBuffer &b, const Values &v, QString *err) {
                       return viaFFmpeg(b,
                                        QStringLiteral("flanger=delay=%1:depth=%2:regen=%3:speed=%4")
                                            .arg(v.value(QStringLiteral("delay")))
                                            .arg(v.value(QStringLiteral("depth")))
                                            .arg(v.value(QStringLiteral("regen")))
                                            .arg(v.value(QStringLiteral("speed"))),
                                        err);
                   },
                   true};
    list << Effect{QStringLiteral("phaser"), QObject::tr("Phaser"), dly, QObject::tr("Swirling phase-shift sweep."),
                   {num(QStringLiteral("delay"), QObject::tr("Delay"), 0.5, 5, 3, 0.1, 1, QStringLiteral(" ms")),
                    num(QStringLiteral("decay"), QObject::tr("Feedback"), 0, 99, 40, 1, 0, QStringLiteral(" %")),
                    num(QStringLiteral("speed"), QObject::tr("Speed"), 0.1, 2, 0.5, 0.05, 2, QStringLiteral(" Hz"))},
                   [](AudioBuffer &b, const Values &v, QString *err) {
                       return viaFFmpeg(b,
                                        QStringLiteral("aphaser=in_gain=0.6:out_gain=0.74:delay=%1:decay=%2:speed=%3")
                                            .arg(v.value(QStringLiteral("delay")))
                                            .arg(v.value(QStringLiteral("decay")) / 100.0)
                                            .arg(v.value(QStringLiteral("speed"))),
                                        err);
                   },
                   true};

    // ------------------------------------------------------------ reverb
    list << Effect{QStringLiteral("reverb"), QObject::tr("Studio Reverb"), rev,
                   QObject::tr("Put the sound in a room, from a small booth to a large hall."),
                   {num(QStringLiteral("room"), QObject::tr("Room size"), 0, 100, 60, 1, 0, QStringLiteral(" %")),
                    num(QStringLiteral("damping"), QObject::tr("Damping"), 0, 100, 50, 1, 0, QStringLiteral(" %")),
                    num(QStringLiteral("width"), QObject::tr("Stereo width"), 0, 100, 100, 1, 0, QStringLiteral(" %")),
                    num(QStringLiteral("predelay"), QObject::tr("Pre-delay"), 0, 200, 10, 1, 0, QStringLiteral(" ms")),
                    num(QStringLiteral("wet"), QObject::tr("Wet"), 0, 100, 30, 1, 0, QStringLiteral(" %")),
                    num(QStringLiteral("dry"), QObject::tr("Dry"), 0, 100, 80, 1, 0, QStringLiteral(" %")),
                    num(QStringLiteral("tail"), QObject::tr("Add tail"), 0, 10, 0, 0.5, 1, QStringLiteral(" s"))},
                   [](AudioBuffer &b, const Values &v, QString *) {
                       Dsp::ReverbSettings s;
                       s.roomSize = v.value(QStringLiteral("room")) / 100.0;
                       s.damping = v.value(QStringLiteral("damping")) / 100.0;
                       s.width = v.value(QStringLiteral("width")) / 100.0;
                       s.preDelayMs = v.value(QStringLiteral("predelay"));
                       s.wet = v.value(QStringLiteral("wet")) / 100.0;
                       s.dry = v.value(QStringLiteral("dry")) / 100.0;
                       s.tailSeconds = v.value(QStringLiteral("tail"));
                       Dsp::reverb(b, s);
                       return true;
                   },
                   false, true};

    // ------------------------------------------------------------ special
    list << Effect{QStringLiteral("reverse"), QObject::tr("Reverse"), spc, QObject::tr("Play backwards."), {},
                   [](AudioBuffer &b, const Values &, QString *) {
                       Dsp::reverse(b);
                       return true;
                   }};
    list << Effect{QStringLiteral("invert"), QObject::tr("Invert"), spc, QObject::tr("Flip the polarity."), {},
                   [](AudioBuffer &b, const Values &, QString *) {
                       Dsp::invert(b);
                       return true;
                   }};
    list << Effect{QStringLiteral("silence"), QObject::tr("Silence"), spc, QObject::tr("Replace with silence."), {},
                   [](AudioBuffer &b, const Values &, QString *) {
                       Dsp::silence(b);
                       return true;
                   }};
    list << Effect{QStringLiteral("swap"), QObject::tr("Swap Channels"), spc, QObject::tr("Swap left and right."), {},
                   [](AudioBuffer &b, const Values &, QString *) {
                       Dsp::swapChannels(b);
                       return true;
                   }};
    list << Effect{QStringLiteral("width"), QObject::tr("Stereo Width"), spc,
                   QObject::tr("Narrow (towards mono) or widen the stereo image."),
                   {num(QStringLiteral("width"), QObject::tr("Width"), 0, 300, 150, 5, 0, QStringLiteral(" %"))},
                   [](AudioBuffer &b, const Values &v, QString *err) {
                       if (b.channels() != 2) {
                           if (err)
                               *err = QObject::tr("Stereo Width needs a stereo file.");
                           return false;
                       }
                       return viaFFmpeg(b,
                                        QStringLiteral("extrastereo=m=%1:c=0").arg(v.value(QStringLiteral("width")) / 100.0),
                                        err);
                   },
                   true};
    return list;
}

} // namespace

Values Effect::defaults() const
{
    Values v;
    for (const Param &p : params)
        v.insert(p.key, p.def);
    return v;
}

const QList<Effect> &all()
{
    static const QList<Effect> list = build();
    return list;
}

const Effect *find(const QString &id)
{
    for (const Effect &e : all())
        if (e.id == id)
            return &e;
    return nullptr;
}

QStringList groups()
{
    QStringList g;
    for (const Effect &e : all())
        if (!g.contains(e.group))
            g << e.group;
    return g;
}

bool run(const QString &id, AudioBuffer &buffer, const Values &values, QString *error)
{
    const Effect *e = find(id);
    if (!e) {
        if (error)
            *error = QObject::tr("Unknown effect %1").arg(id);
        return false;
    }
    Values v = e->defaults();
    for (auto it = values.begin(); it != values.end(); ++it)
        v.insert(it.key(), it.value());
    return e->apply(buffer, v, error);
}

} // namespace Effects
