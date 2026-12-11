#pragma once

#include "AudioBuffer.h"

#include <QAudioFormat>
#include <QObject>
#include <QPointer>
#include <atomic>
#include <memory>
#include <vector>

class QAudioSink;
class QAudioSource;
class QIODevice;
class QTimer;
class PlaybackDevice;

// Playback and recording through Qt Multimedia. Playback reads the source buffer directly, so the
// caller must stop playback before changing that buffer.
class AudioEngine : public QObject
{
    Q_OBJECT
public:
    explicit AudioEngine(QObject *parent = nullptr);
    ~AudioEngine() override;

    // Plays `source` from `from`. With loop, playback wraps from loopEnd back to loopStart;
    // without it, playback stops at `stopAt` (or the end when stopAt <= from).
    bool play(const AudioBuffer *source, int64_t from, int64_t stopAt, bool loop, int64_t loopStart, int64_t loopEnd);
    // Plays a private copy (used for effect previews), optionally looping the whole copy.
    bool playCopy(const AudioBuffer &copy, int64_t from = 0, bool loop = false);
    void stop();
    bool isPlaying() const;
    int64_t position() const; // frame currently heard
    QString lastError() const { return m_error; }

    bool startRecording(int preferredRate, int preferredChannels);
    AudioBuffer stopRecording();
    bool isRecording() const { return m_source != nullptr; }
    double recordedSeconds() const;

signals:
    void positionChanged(qint64 frame);
    void playbackStopped();
    void levels(float left, float right); // peak, linear, since the last signal
    void recordingProgress(double seconds);

private:
    void onTick();
    void onRecordReady();

    std::unique_ptr<QAudioSink> m_sink;
    std::unique_ptr<PlaybackDevice> m_device;
    std::unique_ptr<QAudioSource> m_source;
    QPointer<QIODevice> m_recIo;
    QAudioFormat m_recFormat;
    std::vector<std::vector<float>> m_recData;
    float m_recPeak[2] = {0, 0};
    AudioBuffer m_previewCopy;
    QTimer *m_timer;
    QString m_error;
};
