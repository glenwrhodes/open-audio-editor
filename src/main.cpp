#include "core/Dsp.h"
#include "core/FFmpeg.h"
#include "ui/MainWindow.h"
#include "ui/Theme.h"

#include <QApplication>
#include <QCommandLineParser>
#include <QPixmap>
#include <QTemporaryDir>
#include <QTimer>
#include <cstdio>
#include <cmath>

namespace {

QIcon appIcon()
{
    // Same artwork as the installer and .exe icons (resources/icon-512.png), compiled in.
    QIcon icon;
    const QPixmap art(QStringLiteral(":/icon-512.png"));
    for (int s : {16, 24, 32, 48, 64, 128, 256, 512})
        icon.addPixmap(art.scaled(s, s, Qt::KeepAspectRatio, Qt::SmoothTransformation));
    return icon;
}

// Proves a package is complete: the bundled FFmpeg is found and can write and read back real audio.
int selfTest()
{
    std::printf("Open Audio Editor %s self-test\nffmpeg: %s\n", OAE_VERSION, qPrintable(FFmpeg::ffmpegPath()));
    if (!FFmpeg::available()) {
        std::printf("FAIL: ffmpeg not found\n");
        return 1;
    }
    QTemporaryDir dir;
    const AudioBuffer tone = Dsp::tone(Dsp::Waveform::Sine, 440, -6, 1.0, 48000, 2);
    for (const char *fmt : {"wav", "flac", "mp3", "m4a", "ogg", "opus"}) {
        const QString path = dir.filePath(QStringLiteral("self-test.") + QLatin1String(fmt));
        FFmpeg::ExportOptions o;
        o.format = QLatin1String(fmt);
        QString err;
        AudioBuffer back;
        if (!FFmpeg::encode(tone, path, o, &err) || !FFmpeg::decode(path, back, &err) || back.frames() < 40000 ||
            back.peak() < 0.3f) {
            std::printf("FAIL: %s round trip: %s\n", fmt, qPrintable(err));
            return 1;
        }
        std::printf("ok: %s\n", fmt);
    }
    std::printf("PASS\n");
    return 0;
}

} // namespace

int main(int argc, char *argv[])
{
    QApplication app(argc, argv);
    QApplication::setOrganizationName(QStringLiteral("Tiny Moosh Games"));
    QApplication::setApplicationName(QStringLiteral("Open Audio Editor"));
    QApplication::setApplicationVersion(QStringLiteral(OAE_VERSION));
    QApplication::setWindowIcon(appIcon());
    Theme::apply(app);

    QCommandLineParser parser;
    parser.setApplicationDescription(QStringLiteral("Open Audio Editor"));
    parser.addHelpOption();
    parser.addVersionOption();
    parser.addPositionalArgument(QStringLiteral("files"), QStringLiteral("Audio files to open"), QStringLiteral("[files...]"));
    // Used by the smoke test and for documentation screenshots.
    const QCommandLineOption shot(QStringLiteral("screenshot"), QStringLiteral("Save a screenshot of the window and quit."),
                                  QStringLiteral("png"));
    const QCommandLineOption select(QStringLiteral("select"), QStringLiteral("Select START:END seconds after opening."),
                                    QStringLiteral("range"));
    const QCommandLineOption spectral(QStringLiteral("spectral"), QStringLiteral("Start in the spectral display."));
    const QCommandLineOption size(QStringLiteral("size"), QStringLiteral("Window size WxH."), QStringLiteral("size"));
    const QCommandLineOption self(QStringLiteral("self-test"),
                                  QStringLiteral("Check that the bundled FFmpeg can save and open audio, then quit."));
    const QCommandLineOption effect(QStringLiteral("effect"), QStringLiteral("Open an effect dialog (for --screenshot)."),
                                    QStringLiteral("id"));
    const QCommandLineOption playhead(QStringLiteral("playhead"),
                                      QStringLiteral("Simulated preview position in seconds (with --effect)."),
                                      QStringLiteral("seconds"));
    parser.addOptions({shot, select, spectral, size, self, effect, playhead});
    parser.process(app);
    if (parser.isSet(self))
        return selfTest();

    MainWindow w;
    if (parser.isSet(size)) {
        const QStringList wh = parser.value(size).split(QLatin1Char('x'));
        w.resize(wh.value(0).toInt(), wh.value(1).toInt());
    }
    w.show();
    for (const QString &f : parser.positionalArguments())
        w.openPath(f);
    if (parser.isSet(shot)) {
        w.prepareScreenshot(parser.value(select), parser.isSet(spectral));
        QWidget *target = &w;
        if (parser.isSet(effect))
            if (QWidget *dlg = w.effectDialogForScreenshot(parser.value(effect),
                                                           parser.isSet(playhead) ? parser.value(playhead).toDouble() : -1))
                target = dlg;
        QTimer::singleShot(parser.isSet(effect) ? 3500 : 1500, &w, [target, path = parser.value(shot)] {
            target->grab().save(path);
            QApplication::exit(0);
        });
    }
    return app.exec();
}
