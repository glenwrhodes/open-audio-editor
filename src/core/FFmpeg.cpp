#include "FFmpeg.h"

#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QStandardPaths>
#include <cstring>

namespace {

QString findTool(const QString &name)
{
#ifdef Q_OS_WIN
    const QString exe = name + QStringLiteral(".exe");
#else
    const QString exe = name;
#endif
    const QString appDir = QCoreApplication::applicationDirPath();
    for (const QString &dir : {appDir, appDir + QStringLiteral("/ffmpeg")}) {
        const QString p = QDir(dir).filePath(exe);
        if (QFileInfo::exists(p))
            return p;
    }
    const QString onPath = QStandardPaths::findExecutable(name);
    return onPath.isEmpty() ? exe : onPath;
}

// Runs a process, feeding `input` to stdin in chunks while collecting stdout, so neither pipe can
// fill up and deadlock. `onOutput` receives stdout as it arrives.
bool runPipe(const QString &program, const QStringList &args, const char *input, qint64 inputSize,
             const std::function<void(const QByteArray &)> &onOutput, QString *error,
             const std::function<void(qint64 written)> &onWritten = {}, const std::atomic_bool *cancel = nullptr)
{
    QProcess proc;
    proc.setProgram(program);
    proc.setArguments(args);
    proc.start(input ? QIODevice::ReadWrite : QIODevice::ReadOnly);
    if (!proc.waitForStarted(15000)) {
        if (error)
            *error = QObject::tr("Could not start FFmpeg (%1). Run scripts/fetch-ffmpeg.ps1 or put ffmpeg on PATH.")
                         .arg(program);
        return false;
    }
    qint64 written = 0;
    const qint64 chunk = 1 << 20;
    bool closed = input == nullptr;
    QByteArray err;
    while (true) {
        if (cancel && cancel->load()) {
            proc.kill();
            proc.waitForFinished(3000);
            if (error)
                *error = QObject::tr("Cancelled");
            return false;
        }
        if (!closed) {
            if (proc.bytesToWrite() < 4 * chunk && written < inputSize) {
                const qint64 n = std::min(chunk, inputSize - written);
                proc.write(input + written, n);
                written += n;
                if (onWritten)
                    onWritten(written);
            }
            if (written >= inputSize && proc.bytesToWrite() == 0) {
                proc.closeWriteChannel();
                closed = true;
            }
            proc.waitForBytesWritten(20);
        }
        proc.waitForReadyRead(closed ? 50 : 1);
        const QByteArray out = proc.readAllStandardOutput();
        if (!out.isEmpty() && onOutput)
            onOutput(out);
        err += proc.readAllStandardError();
        if (proc.state() == QProcess::NotRunning)
            break;
    }
    const QByteArray rest = proc.readAllStandardOutput();
    if (!rest.isEmpty() && onOutput)
        onOutput(rest);
    err += proc.readAllStandardError();
    if (proc.exitStatus() != QProcess::NormalExit || proc.exitCode() != 0) {
        if (error) {
            QString msg = QString::fromUtf8(err).trimmed();
            if (msg.size() > 800)
                msg = msg.right(800);
            *error = msg.isEmpty() ? QObject::tr("FFmpeg failed (exit code %1)").arg(proc.exitCode()) : msg;
        }
        return false;
    }
    return true;
}

} // namespace

namespace FFmpeg {

QString ffmpegPath()
{
    static const QString p = findTool(QStringLiteral("ffmpeg"));
    return p;
}

QString ffprobePath()
{
    static const QString p = findTool(QStringLiteral("ffprobe"));
    return p;
}

bool available()
{
    QProcess p;
    p.start(ffmpegPath(), {QStringLiteral("-version")});
    return p.waitForFinished(10000) && p.exitCode() == 0;
}

ProbeInfo probe(const QString &path)
{
    ProbeInfo info;
    QProcess p;
    p.start(ffprobePath(), {QStringLiteral("-v"), QStringLiteral("error"), QStringLiteral("-select_streams"),
                            QStringLiteral("a:0"), QStringLiteral("-show_entries"),
                            QStringLiteral("stream=codec_name,sample_rate,channels,bits_per_raw_sample,"
                                           "bits_per_sample,bit_rate,duration:format=duration,bit_rate"),
                            QStringLiteral("-of"), QStringLiteral("json"), path});
    if (!p.waitForStarted(15000)) {
        info.error = QObject::tr("Could not start ffprobe (%1)").arg(ffprobePath());
        return info;
    }
    p.waitForFinished(60000);
    const QJsonObject root = QJsonDocument::fromJson(p.readAllStandardOutput()).object();
    const QJsonArray streams = root.value(QStringLiteral("streams")).toArray();
    if (streams.isEmpty()) {
        const QString err = QString::fromUtf8(p.readAllStandardError()).trimmed();
        info.error = err.isEmpty() ? QObject::tr("No audio stream found") : err;
        return info;
    }
    const QJsonObject s = streams.first().toObject();
    const QJsonObject f = root.value(QStringLiteral("format")).toObject();
    info.codec = s.value(QStringLiteral("codec_name")).toString();
    info.sampleRate = s.value(QStringLiteral("sample_rate")).toString().toInt();
    info.channels = s.value(QStringLiteral("channels")).toInt();
    info.bitsPerSample = s.value(QStringLiteral("bits_per_raw_sample")).toString().toInt();
    if (info.bitsPerSample == 0)
        info.bitsPerSample = s.value(QStringLiteral("bits_per_sample")).toInt();
    info.bitRate = s.value(QStringLiteral("bit_rate")).toString().toLongLong();
    if (info.bitRate == 0)
        info.bitRate = f.value(QStringLiteral("bit_rate")).toString().toLongLong();
    info.duration = s.value(QStringLiteral("duration")).toString().toDouble();
    if (info.duration <= 0)
        info.duration = f.value(QStringLiteral("duration")).toString().toDouble();
    info.ok = info.sampleRate > 0 && info.channels > 0;
    if (!info.ok)
        info.error = QObject::tr("Unsupported audio stream");
    return info;
}

bool decode(const QString &path, AudioBuffer &out, QString *error, const Progress &progress,
            const std::atomic_bool *cancel)
{
    const ProbeInfo info = probe(path);
    if (!info.ok) {
        if (error)
            *error = info.error;
        return false;
    }
    const int ch = info.channels;
    const QStringList args = {QStringLiteral("-v"),      QStringLiteral("error"), QStringLiteral("-nostdin"),
                              QStringLiteral("-i"),      path,                    QStringLiteral("-map"),
                              QStringLiteral("0:a:0"),   QStringLiteral("-vn"),   QStringLiteral("-f"),
                              QStringLiteral("f32le"),   QStringLiteral("-acodec"), QStringLiteral("pcm_f32le"),
                              QStringLiteral("-ar"),     QString::number(info.sampleRate),
                              QStringLiteral("-ac"),     QString::number(ch),     QStringLiteral("pipe:1")};
    const double expectedBytes = info.duration * info.sampleRate * ch * 4.0;
    QByteArray pending;
    std::vector<std::vector<float>> planes(static_cast<size_t>(ch));
    if (expectedBytes > 0)
        for (auto &pl : planes)
            pl.reserve(size_t(info.duration * info.sampleRate) + 4096);
    qint64 total = 0;
    const qint64 frameBytes = qint64(ch) * 4;
    auto sink = [&](const QByteArray &data) {
        pending += data;
        total += data.size();
        const qint64 frames = pending.size() / frameBytes;
        const float *f = reinterpret_cast<const float *>(pending.constData());
        for (qint64 i = 0; i < frames; ++i)
            for (int c = 0; c < ch; ++c)
                planes[size_t(c)].push_back(f[i * ch + c]);
        pending.remove(0, int(frames * frameBytes));
        if (progress && expectedBytes > 0)
            progress(std::min(1.0, total / expectedBytes));
    };
    if (!runPipe(ffmpegPath(), args, nullptr, 0, sink, error, {}, cancel))
        return false;
    AudioBuffer b(ch, 0, info.sampleRate);
    for (int c = 0; c < ch; ++c)
        b.channelVector(c) = std::move(planes[size_t(c)]);
    out = std::move(b);
    return true;
}

const QList<FormatInfo> &exportFormats()
{
    static const QList<FormatInfo> list = {
        {QStringLiteral("wav"), QStringLiteral("WAV"), QStringLiteral("wav"), true},
        {QStringLiteral("flac"), QStringLiteral("FLAC"), QStringLiteral("flac"), true},
        {QStringLiteral("aiff"), QStringLiteral("AIFF"), QStringLiteral("aiff"), true},
        {QStringLiteral("mp3"), QStringLiteral("MP3"), QStringLiteral("mp3"), false},
        {QStringLiteral("m4a"), QStringLiteral("AAC (M4A)"), QStringLiteral("m4a"), false},
        {QStringLiteral("ogg"), QStringLiteral("Ogg Vorbis"), QStringLiteral("ogg"), false},
        {QStringLiteral("opus"), QStringLiteral("Opus"), QStringLiteral("opus"), false},
    };
    return list;
}

QString formatForPath(const QString &path)
{
    const QString ext = QFileInfo(path).suffix().toLower();
    if (ext == QLatin1String("wave"))
        return QStringLiteral("wav");
    if (ext == QLatin1String("aif") || ext == QLatin1String("aifc"))
        return QStringLiteral("aiff");
    if (ext == QLatin1String("aac") || ext == QLatin1String("mp4"))
        return QStringLiteral("m4a");
    if (ext == QLatin1String("oga"))
        return QStringLiteral("ogg");
    for (const FormatInfo &f : exportFormats())
        if (f.extension == ext)
            return f.id;
    return {};
}

ExportOptions defaultOptionsFor(const QString &path, const ProbeInfo &info)
{
    ExportOptions o;
    o.format = formatForPath(path);
    if (o.format.isEmpty())
        o.format = QStringLiteral("wav");
    if (info.codec.contains(QLatin1String("f32")) || info.codec.contains(QLatin1String("f64")))
        o.bitDepth = 32;
    else if (info.bitsPerSample > 0 && info.bitsPerSample <= 16)
        o.bitDepth = 16;
    else
        o.bitDepth = 24;
    if (o.format == QLatin1String("flac") && o.bitDepth == 32)
        o.bitDepth = 24;
    if (info.bitRate > 0) {
        const int kbps = int(info.bitRate / 1000);
        static const int steps[] = {64, 96, 128, 160, 192, 224, 256, 320};
        int best = 192;
        for (int s : steps)
            if (std::abs(s - kbps) < std::abs(best - kbps))
                best = s;
        o.bitrateKbps = best;
    }
    return o;
}

QStringList encodeArgs(const ExportOptions &o)
{
    QStringList a;
    const QString f = o.format;
    if (f == QLatin1String("wav")) {
        a << QStringLiteral("-c:a")
          << (o.bitDepth == 16 ? QStringLiteral("pcm_s16le")
                               : o.bitDepth == 32 ? QStringLiteral("pcm_f32le") : QStringLiteral("pcm_s24le"));
        a << QStringLiteral("-f") << QStringLiteral("wav");
    } else if (f == QLatin1String("aiff")) {
        a << QStringLiteral("-c:a")
          << (o.bitDepth == 16 ? QStringLiteral("pcm_s16be")
                               : o.bitDepth == 32 ? QStringLiteral("pcm_s32be") : QStringLiteral("pcm_s24be"));
        a << QStringLiteral("-f") << QStringLiteral("aiff");
    } else if (f == QLatin1String("flac")) {
        a << QStringLiteral("-c:a") << QStringLiteral("flac");
        if (o.bitDepth == 16)
            a << QStringLiteral("-sample_fmt") << QStringLiteral("s16");
        else
            a << QStringLiteral("-sample_fmt") << QStringLiteral("s32") << QStringLiteral("-bits_per_raw_sample")
              << QStringLiteral("24");
        a << QStringLiteral("-f") << QStringLiteral("flac");
    } else if (f == QLatin1String("mp3")) {
        a << QStringLiteral("-c:a") << QStringLiteral("libmp3lame");
        if (o.vbr)
            a << QStringLiteral("-q:a") << QString::number(o.vbrQuality);
        else
            a << QStringLiteral("-b:a") << QStringLiteral("%1k").arg(o.bitrateKbps);
        a << QStringLiteral("-f") << QStringLiteral("mp3");
    } else if (f == QLatin1String("m4a")) {
        a << QStringLiteral("-c:a") << QStringLiteral("aac") << QStringLiteral("-b:a")
          << QStringLiteral("%1k").arg(o.bitrateKbps) << QStringLiteral("-movflags") << QStringLiteral("+faststart")
          << QStringLiteral("-f") << QStringLiteral("ipod");
    } else if (f == QLatin1String("ogg")) {
        a << QStringLiteral("-c:a") << QStringLiteral("libvorbis") << QStringLiteral("-b:a")
          << QStringLiteral("%1k").arg(o.bitrateKbps) << QStringLiteral("-f") << QStringLiteral("ogg");
    } else if (f == QLatin1String("opus")) {
        a << QStringLiteral("-c:a") << QStringLiteral("libopus") << QStringLiteral("-b:a")
          << QStringLiteral("%1k").arg(o.bitrateKbps) << QStringLiteral("-f") << QStringLiteral("opus");
    }
    if (o.sampleRate > 0)
        a << QStringLiteral("-ar") << QString::number(o.sampleRate);
    return a;
}

bool encode(const AudioBuffer &buffer, const QString &path, const ExportOptions &opt, QString *error,
            const Progress &progress)
{
    if (buffer.channels() == 0) {
        if (error)
            *error = QObject::tr("Nothing to save");
        return false;
    }
    const std::vector<float> data = buffer.interleaved();
    QStringList args = {QStringLiteral("-y"),     QStringLiteral("-v"),  QStringLiteral("error"),
                        QStringLiteral("-f"),     QStringLiteral("f32le"), QStringLiteral("-ar"),
                        QString::number(buffer.sampleRate()), QStringLiteral("-ac"),
                        QString::number(buffer.channels()), QStringLiteral("-i"), QStringLiteral("pipe:0")};
    args << encodeArgs(opt);
    // Write to a temp file first so a failed export never destroys the original.
    const QString tmp = path + QStringLiteral(".partial");
    args << tmp;
    const qint64 bytes = qint64(data.size()) * 4;
    const bool ok = runPipe(ffmpegPath(), args, reinterpret_cast<const char *>(data.data()), bytes, {}, error,
                            [&](qint64 w) {
                                if (progress && bytes > 0)
                                    progress(double(w) / bytes);
                            });
    if (!ok) {
        QFile::remove(tmp);
        return false;
    }
    if (QFileInfo::exists(path) && !QFile::remove(path)) {
        QFile::remove(tmp);
        if (error)
            *error = QObject::tr("Could not replace %1 (is it open in another program?)").arg(path);
        return false;
    }
    if (!QFile::rename(tmp, path)) {
        if (error)
            *error = QObject::tr("Could not write %1").arg(path);
        return false;
    }
    return true;
}

bool filter(const AudioBuffer &in, const QString &graph, AudioBuffer &out, QString *error, int outRate,
            int outChannels)
{
    const int ch = in.channels();
    if (ch == 0 || in.isEmpty()) {
        out = in;
        return true;
    }
    const int rate = outRate > 0 ? outRate : in.sampleRate();
    const int och = outChannels > 0 ? outChannels : ch;
    const std::vector<float> data = in.interleaved();
    const QStringList args = {QStringLiteral("-v"),     QStringLiteral("error"), QStringLiteral("-nostdin"),
                              QStringLiteral("-f"),     QStringLiteral("f32le"), QStringLiteral("-ar"),
                              QString::number(in.sampleRate()), QStringLiteral("-ac"), QString::number(ch),
                              QStringLiteral("-i"),     QStringLiteral("pipe:0"), QStringLiteral("-af"), graph,
                              QStringLiteral("-f"),     QStringLiteral("f32le"), QStringLiteral("-acodec"),
                              QStringLiteral("pcm_f32le"), QStringLiteral("-ar"), QString::number(rate),
                              QStringLiteral("-ac"),    QString::number(och),    QStringLiteral("pipe:1")};
    QByteArray result;
    result.reserve(int(std::min<qint64>(qint64(data.size()) * 4 + 65536, 0x7fff0000)));
    if (!runPipe(ffmpegPath(), args, reinterpret_cast<const char *>(data.data()), qint64(data.size()) * 4,
                 [&](const QByteArray &b) { result += b; }, error))
        return false;
    const int64_t frames = result.size() / (4 * och);
    out = AudioBuffer::fromInterleaved(reinterpret_cast<const float *>(result.constData()), frames, och, rate);
    return true;
}

} // namespace FFmpeg
