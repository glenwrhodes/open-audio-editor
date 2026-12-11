#pragma once

#include "AudioBuffer.h"

#include <QString>
#include <QStringList>
#include <atomic>
#include <functional>

// Everything that goes through the bundled ffmpeg/ffprobe executables: probing, decoding to
// 32-bit float, encoding and running FFmpeg audio filter graphs.
namespace FFmpeg {

QString ffmpegPath();
QString ffprobePath();
bool available();

struct ProbeInfo
{
    bool ok = false;
    int sampleRate = 0;
    int channels = 0;
    double duration = 0;
    QString codec;      // e.g. "pcm_s24le", "mp3", "aac"
    int bitsPerSample = 0;
    qint64 bitRate = 0;
    QString error;
};
ProbeInfo probe(const QString &path);

using Progress = std::function<void(double fraction)>;

// Decodes the first audio stream to float. Keeps the file's own sample rate and channel count.
bool decode(const QString &path, AudioBuffer &out, QString *error = nullptr, const Progress &progress = {},
            const std::atomic_bool *cancel = nullptr);

// ---------------------------------------------------------------- export formats
struct ExportOptions
{
    QString format = QStringLiteral("wav"); // wav, flac, aiff, mp3, m4a, ogg, opus
    int bitDepth = 24;                     // wav/aiff/flac: 16, 24, 32 (32 = float for wav/aiff)
    int bitrateKbps = 192;                 // lossy formats
    bool vbr = false;                      // mp3: VBR quality instead of CBR
    int vbrQuality = 2;                    // mp3 -q:a 0 (best) .. 9
    int sampleRate = 0;                    // 0 = keep
};

struct FormatInfo
{
    QString id;
    QString name;
    QString extension;
    bool lossless;
};
const QList<FormatInfo> &exportFormats();
// Format id for a file name (by extension), or empty when it can't be written.
QString formatForPath(const QString &path);
// Reasonable options for writing back a file that was opened with the given probe info.
ExportOptions defaultOptionsFor(const QString &path, const ProbeInfo &info);
QStringList encodeArgs(const ExportOptions &opt);

bool encode(const AudioBuffer &buffer, const QString &path, const ExportOptions &opt, QString *error = nullptr,
            const Progress &progress = {});

// Runs an FFmpeg -af filter graph over the buffer. The output may have a different length.
// `outRate` lets a filter (e.g. aresample) change the sample rate; 0 keeps it.
bool filter(const AudioBuffer &in, const QString &graph, AudioBuffer &out, QString *error = nullptr, int outRate = 0,
            int outChannels = 0);

} // namespace FFmpeg
